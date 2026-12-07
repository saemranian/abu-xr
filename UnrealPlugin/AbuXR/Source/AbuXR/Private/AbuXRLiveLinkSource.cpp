#include "AbuXRLiveLinkSource.h"
#include "AbuClockTimecodeProvider.h"
#include "AbuClockCustomTimeStep.h"
#include "Engine/Engine.h"
#include "Common/UdpSocketBuilder.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"
#include "Roles/LiveLinkCameraRole.h"
#include "Roles/LiveLinkCameraTypes.h"
#include "HAL/RunnableThread.h"
#include "Misc/ScopeLock.h"
#include "Misc/Timecode.h"
#include "Misc/FrameRate.h"
#include "Misc/QualifiedFrameTime.h"
#include "ILiveLinkClient.h"
#include "Async/Async.h"
#include "UObject/UnrealType.h"

void UAbuXRLiveLinkSourceSettings::ConfigureEngineTimecodeAndGenlock()
{
	if (!GEngine)
	{
		return;
	}

	UAbuClockTimecodeProvider* TimecodeProvider = NewObject<UAbuClockTimecodeProvider>(GEngine);
	if (TimecodeProvider)
	{
		TimecodeProvider->FrameRateNumerator = FMath::Max(1, FrameRateNumerator);
		TimecodeProvider->FrameRateDenominator = FMath::Max(1, FrameRateDenominator);
		TimecodeProvider->bDropFrame = bDropFrame;
		GEngine->SetTimecodeProvider(TimecodeProvider);
	}

	UAbuClockCustomTimeStep* CustomTimeStep = NewObject<UAbuClockCustomTimeStep>(GEngine);
	if (CustomTimeStep)
	{
		CustomTimeStep->TargetFrameRate = FFrameRate(FMath::Max(1, FrameRateNumerator), FMath::Max(1, FrameRateDenominator));
		CustomTimeStep->bDropFrame = bDropFrame;
		GEngine->SetCustomTimeStep(CustomTimeStep);
	}

	bEngineGenlockConfigured = true;

	UE_LOG(LogTemp, Log, TEXT("[AbuXR] 1-Click Configured UE5 TimecodeProvider & CustomTimeStep (%d/%d, DF=%d)"),
		FrameRateNumerator, FrameRateDenominator, bDropFrame ? 1 : 0);
}

FAbuXRLiveLinkSource::FAbuXRLiveLinkSource(const FAbuXRConnectionSettings& InConnectionSettings)
	: LiveLinkClient(nullptr)
	, BindIPAddress(InConnectionSettings.BindIPAddress.IsEmpty() ? TEXT("0.0.0.0") : InConnectionSettings.BindIPAddress)
	, UDPPort(FMath::Clamp(InConnectionSettings.UDPPort > 0 ? InConnectionSettings.UDPPort : 8081, 1024, 65535))
	, Socket(nullptr)
	, Thread(nullptr)
	, bIsRunning(false)
	, SubjectName(InConnectionSettings.SubjectName.IsNone() ? FName(TEXT("AbuXR")) : InConnectionSettings.SubjectName)
	, bSubjectRegistered(false)
	, TotalReceivedPackets(0)
	, LastPacketPlatformSeconds(0.0)
{
}

FAbuXRLiveLinkSource::FAbuXRLiveLinkSource(int32 InPort)
	: LiveLinkClient(nullptr)
	, BindIPAddress(TEXT("0.0.0.0"))
	, UDPPort(FMath::Clamp(InPort > 0 ? InPort : 8081, 1024, 65535))
	, Socket(nullptr)
	, Thread(nullptr)
	, bIsRunning(false)
	, SubjectName(TEXT("AbuXR"))
	, bSubjectRegistered(false)
	, TotalReceivedPackets(0)
	, LastPacketPlatformSeconds(0.0)
{
}

FAbuXRLiveLinkSource::~FAbuXRLiveLinkSource()
{
	StopReceiverThread();
}

void FAbuXRLiveLinkSource::ReceiveClient(ILiveLinkClient* InClient, FGuid InSourceGuid)
{
	LiveLinkClient = InClient;
	SourceGuid = InSourceGuid;

	if (!bIsRunning)
	{
		StartReceiverThread();
	}

	const FString MasterHost = SavedSettings.IsValid() && !SavedSettings->AbuClockMasterHost.IsEmpty()
		? SavedSettings->AbuClockMasterHost
		: TEXT("127.0.0.1");
	const int32 RestPort = SavedSettings.IsValid() ? SavedSettings->AbuClockRestPort : 7878;

	FAbuClockRuntimeBridge::Get().RegisterNodeWithAbuClock(
		MasterHost,
		RestPort,
		FString::Printf(TEXT("UE5-AbuXR-%s"), FPlatformProcess::ComputerName()),
		UDPPort
	);
}

bool FAbuXRLiveLinkSource::IsSourceStillValid() const
{
	return bIsRunning && Socket != nullptr;
}

bool FAbuXRLiveLinkSource::RequestSourceShutdown()
{
	StopReceiverThread();
	return true;
}

void FAbuXRLiveLinkSource::InitializeSettings(ULiveLinkSourceSettings* Settings)
{
	UAbuXRLiveLinkSourceSettings* SourceSettings = Cast<UAbuXRLiveLinkSourceSettings>(Settings);
	if (SourceSettings)
	{
		SourceSettings->BindIPAddress = BindIPAddress;
		SourceSettings->Port = UDPPort;
		SourceSettings->SubjectName = SubjectName;
		SavedSettings = SourceSettings;

		FAbuXRConnectionSettings ConnSettings;
		ConnSettings.BindIPAddress = BindIPAddress;
		ConnSettings.UDPPort = UDPPort;
		ConnSettings.SubjectName = SubjectName;
		FString ExportedConnStr;
		FAbuXRConnectionSettings::StaticStruct()->ExportText(ExportedConnStr, &ConnSettings, nullptr, nullptr, PPF_None, nullptr);
		SourceSettings->ConnectionString = ExportedConnStr;
	}
}

TSubclassOf<ULiveLinkSourceSettings> FAbuXRLiveLinkSource::GetSettingsClass() const
{
	return UAbuXRLiveLinkSourceSettings::StaticClass();
}

void FAbuXRLiveLinkSource::OnSettingsChanged(ULiveLinkSourceSettings* Settings, const FPropertyChangedEvent& PropertyChangedEvent)
{
	ILiveLinkSource::OnSettingsChanged(Settings, PropertyChangedEvent);

	UAbuXRLiveLinkSourceSettings* SourceSettings = Cast<UAbuXRLiveLinkSourceSettings>(Settings);
	if (!SourceSettings)
	{
		return;
	}

	const FName PropertyName = PropertyChangedEvent.Property ? PropertyChangedEvent.Property->GetFName() : NAME_None;
	const FName MemberName = PropertyChangedEvent.MemberProperty ? PropertyChangedEvent.MemberProperty->GetFName() : NAME_None;

	const bool bEndpointChanged =
		PropertyName == GET_MEMBER_NAME_CHECKED(UAbuXRLiveLinkSourceSettings, Port) ||
		MemberName == GET_MEMBER_NAME_CHECKED(UAbuXRLiveLinkSourceSettings, Port) ||
		PropertyName == GET_MEMBER_NAME_CHECKED(UAbuXRLiveLinkSourceSettings, BindIPAddress) ||
		MemberName == GET_MEMBER_NAME_CHECKED(UAbuXRLiveLinkSourceSettings, BindIPAddress);

	const bool bSubjectChanged =
		PropertyName == GET_MEMBER_NAME_CHECKED(UAbuXRLiveLinkSourceSettings, SubjectName) ||
		MemberName == GET_MEMBER_NAME_CHECKED(UAbuXRLiveLinkSourceSettings, SubjectName);

	if (bSubjectChanged)
	{
		const FName NewSubject = SourceSettings->SubjectName.IsNone() ? FName(TEXT("AbuXR")) : SourceSettings->SubjectName;
		if (NewSubject != SubjectName)
		{
			if (LiveLinkClient && bSubjectRegistered)
			{
				LiveLinkClient->RemoveSubject_AnyThread({ SourceGuid, SubjectName });
			}
			SubjectName = NewSubject;
			bSubjectRegistered = false;
		}
	}

	if (bEndpointChanged)
	{
		const int32 ClampedPort = FMath::Clamp(SourceSettings->Port, 1024, 65535);
		const FString CleanBindIP = SourceSettings->BindIPAddress.IsEmpty() ? TEXT("0.0.0.0") : SourceSettings->BindIPAddress.TrimStartAndEnd();
		if (ClampedPort != UDPPort || CleanBindIP != BindIPAddress)
		{
			StopReceiverThread();
			UDPPort = ClampedPort;
			BindIPAddress = CleanBindIP;
			StartReceiverThread();
		}
	}

	if (bEndpointChanged || bSubjectChanged)
	{
		FAbuXRConnectionSettings ConnSettings;
		ConnSettings.BindIPAddress = BindIPAddress;
		ConnSettings.UDPPort = UDPPort;
		ConnSettings.SubjectName = SubjectName;
		FString ExportedConnStr;
		FAbuXRConnectionSettings::StaticStruct()->ExportText(ExportedConnStr, &ConnSettings, nullptr, nullptr, PPF_None, nullptr);
		SourceSettings->ConnectionString = ExportedConnStr;
	}
}

FText FAbuXRLiveLinkSource::GetSourceType() const
{
	return FText::FromString(FString::Printf(TEXT("Abu XR Live Link (v%s)"), ABUXR_VERSION_STRING));
}

FText FAbuXRLiveLinkSource::GetSourceMachineName() const
{
	return FText::FromString(FString::Printf(TEXT("%s:%d (%s)"), *BindIPAddress, UDPPort, *SubjectName.ToString()));
}

FText FAbuXRLiveLinkSource::GetSourceStatus() const
{
	if (!bIsRunning || Socket == nullptr)
	{
		return FText::FromString(TEXT("Disconnected (Socket Unbound)"));
	}
	const int64 PktCount = TotalReceivedPackets.Load();
	if (PktCount == 0)
	{
		return FText::FromString(FString::Printf(TEXT("Listening on UDP %s:%d (Waiting for Stream...)"), *BindIPAddress, UDPPort));
	}
	const double ElapsedSec = FPlatformTime::Seconds() - LastPacketPlatformSeconds.Load();
	if (ElapsedSec <= 2.0)
	{
		return FText::FromString(FString::Printf(TEXT("ONLINE • Streaming (%lld pkts | SMPTE ST 2059)"), static_cast<long long>(PktCount)));
	}
	return FText::FromString(FString::Printf(TEXT("STALE / OFFLINE (No UDP packets for %.1fs)"), ElapsedSec));
}

FText FAbuXRLiveLinkSource::GetSourceToolTip() const
{
	return FText::FromString(FString::Printf(
		TEXT("Abu XR Live Link Receiver listening on %s:%d (Subject: %s). Supports LiveLink JSON, SMPTE FreeD-TC 0xD2 (41B), FreeD 0xD1 (29B/37B), and OpenTrackIO (OTrk)."),
		*BindIPAddress, UDPPort, *SubjectName.ToString()
	));
}

void FAbuXRLiveLinkSource::StartReceiverThread()
{
	bIsRunning = true;

	FIPv4Address ParsedAddr = FIPv4Address::Any;
	if (!BindIPAddress.IsEmpty() && BindIPAddress != TEXT("0.0.0.0"))
	{
		if (!FIPv4Address::Parse(BindIPAddress, ParsedAddr))
		{
			UE_LOG(LogTemp, Warning, TEXT("[AbuXR] Invalid BindIPAddress '%s'; falling back to 0.0.0.0"), *BindIPAddress);
			ParsedAddr = FIPv4Address::Any;
		}
	}
	const FIPv4Endpoint BindEndpoint(ParsedAddr, static_cast<uint16>(UDPPort));

	// Bind socket with SO_REUSEADDR and 256KB buffer for high-rate telemetry + LiDAR chunks
	Socket = FUdpSocketBuilder(TEXT("AbuXRUDPSocket"))
		.BoundToEndpoint(BindEndpoint)
		.AsNonBlocking()
		.WithReceiveBufferSize(256 * 1024)
		.WithMulticastLoopback()
		.AsReusable();

	if (Socket)
	{
		Thread = FRunnableThread::Create(this, TEXT("AbuXRReceiverThread"), 0, TPri_AboveNormal);
		UE_LOG(LogTemp, Log, TEXT("[AbuXR] Listening on UDP %s"), *BindEndpoint.ToString());
	}
	else
	{
		bIsRunning = false;
		UE_LOG(LogTemp, Error, TEXT("[AbuXR] Failed to bind UDP socket on %s"), *BindEndpoint.ToString());
	}
}

void FAbuXRLiveLinkSource::StopReceiverThread()
{
	bIsRunning = false;
	if (Thread)
	{
		Thread->WaitForCompletion();
		delete Thread;
		Thread = nullptr;
	}
	if (Socket)
	{
		Socket->Close();
		if (ISocketSubsystem* SocketSub = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM))
		{
			SocketSub->DestroySocket(Socket);
		}
		Socket = nullptr;
	}
}

uint32 FAbuXRLiveLinkSource::Run()
{
	ISocketSubsystem* SocketSub = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!SocketSub)
	{
		return 0;
	}

	TSharedRef<FInternetAddr> SenderAddr = SocketSub->CreateInternetAddr();
	TArray<uint8> RecvBuffer;
	RecvBuffer.SetNumUninitialized(65536);

	while (bIsRunning)
	{
		uint32 Size = 0;
		while (bIsRunning && Socket && Socket->HasPendingData(Size))
		{
			int32 Read = 0;
			if (Socket->RecvFrom(RecvBuffer.GetData(), RecvBuffer.Num() - 1, Read, *SenderAddr))
			{
				if (Read > 0)
				{
					RecvBuffer[Read] = 0;
					ProcessRawDatagram(RecvBuffer.GetData(), Read);
				}
			}
			else
			{
				break;
			}
		}
		FPlatformProcess::Sleep(0.0005f); // Sub-millisecond poll interval for low-latency tracking
	}

	return 0;
}

void FAbuXRLiveLinkSource::Stop()
{
	bIsRunning = false;
}

void FAbuXRLiveLinkSource::Exit()
{
}

int32 FAbuXRLiveLinkSource::UnpackFreeD24(const uint8* Bytes3)
{
	int32 Val = (static_cast<int32>(Bytes3[0]) << 16) | (static_cast<int32>(Bytes3[1]) << 8) | static_cast<int32>(Bytes3[2]);
	if ((Val & 0x00800000) != 0)
	{
		Val -= 0x01000000;
	}
	return Val;
}

uint32 FAbuXRLiveLinkSource::ReadUInt32BE(const uint8* Bytes4)
{
	return (static_cast<uint32>(Bytes4[0]) << 24)
		| (static_cast<uint32>(Bytes4[1]) << 16)
		| (static_cast<uint32>(Bytes4[2]) << 8)
		| static_cast<uint32>(Bytes4[3]);
}

uint64 FAbuXRLiveLinkSource::ReadUInt64BE(const uint8* Bytes8)
{
	uint64 Result = 0;
	for (int32 i = 0; i < 8; ++i)
	{
		Result = (Result << 8) | static_cast<uint64>(Bytes8[i]);
	}
	return Result;
}

void FAbuXRLiveLinkSource::ProcessRawDatagram(const uint8* Data, int32 Size)
{
	if (!LiveLinkClient || Data == nullptr || Size <= 0)
	{
		return;
	}

	// 1. Check for Binary FreeD (0xD1 = 29B/37B, 0xD2 = 41B SMPTE FreeD-TC)
	if ((Data[0] == 0xD1 && Size >= 29) || (Data[0] == 0xD2 && Size >= 41))
	{
		ProcessFreeDPacket(Data, Size);
		return;
	}

	// 2. Check for OpenTrackIO ("OTrk" 17-byte binary header + UTF-8 JSON payload)
	if (Size > 17 && Data[0] == 'O' && Data[1] == 'T' && Data[2] == 'r' && Data[3] == 'k')
	{
		ProcessOpenTrackIOPacket(Data, Size);
		return;
	}

	// 3. Default: Enriched LiveLink JSON
	FString PacketData = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Data));
	ProcessJsonPacket(PacketData, TEXT("LiveLink JSON"));
}

void FAbuXRLiveLinkSource::ProcessFreeDPacket(const uint8* Data, int32 Size)
{
	const bool bIsD2 = (Data[0] == 0xD2 && Size >= 41);
	const double PitchDeg = static_cast<double>(UnpackFreeD24(&Data[2])) / 32768.0;
	const double YawDeg = static_cast<double>(UnpackFreeD24(&Data[5])) / 32768.0;
	const double RollDeg = static_cast<double>(UnpackFreeD24(&Data[8])) / 32768.0;

	// FreeD packs PosZ, PosX, PosY in 1/64 mm -> convert to cm (divide by 640.0)
	const double ZCm = static_cast<double>(UnpackFreeD24(&Data[11])) / 640.0;
	const double XCm = static_cast<double>(UnpackFreeD24(&Data[14])) / 640.0;
	const double YCm = static_cast<double>(UnpackFreeD24(&Data[17])) / 640.0;

	const int32 ZoomRaw = UnpackFreeD24(&Data[20]);
	const int32 FocusRaw = UnpackFreeD24(&Data[23]);
	const double FocalLengthMm = (ZoomRaw > 0) ? (static_cast<double>(ZoomRaw) / 100.0) : 24.0;
	const double FocusDistanceCm = (FocusRaw > 0) ? (static_cast<double>(FocusRaw) / 10.0) : 150.0;

	int32 FpsNum = 30000;
	int32 FpsDen = 1001;
	bool bDropFrame = true;
	if (SavedSettings.IsValid())
	{
		FpsNum = SavedSettings->FrameRateNumerator;
		FpsDen = SavedSettings->FrameRateDenominator;
		bDropFrame = SavedSettings->bDropFrame;
	}

	uint64 TaiNs = 0;
	uint32 BcdTimecode = 0;
	FString SmpteString;
	double SubframePhase = 0.0;

	if (bIsD2)
	{
		BcdTimecode = ReadUInt32BE(&Data[29]);
		TaiNs = ReadUInt64BE(&Data[33]);
		bDropFrame = bDropFrame || ((BcdTimecode & (1U << 6)) != 0);

		AbuClockCFrameSnapshot Snap{};
		FAbuClockRuntimeBridge::Get().SynthesizeFromTaiNs(TaiNs, FpsNum, FpsDen, bDropFrame, Snap);
		SubframePhase = Snap.phase;

		const FTimecode DecodedTc = FAbuClockRuntimeBridge::DecodeBcdTimecode(BcdTimecode, bDropFrame);
		SmpteString = FAbuClockRuntimeBridge::FormatSmpteString(
			static_cast<uint8>(DecodedTc.Hours),
			static_cast<uint8>(DecodedTc.Minutes),
			static_cast<uint8>(DecodedTc.Seconds),
			static_cast<uint8>(DecodedTc.Frames),
			DecodedTc.bDropFrameFormat,
			SubframePhase
		);
	}
	else
	{
		if (Size >= 37)
		{
			const uint64 UtcMs = ReadUInt64BE(&Data[29]);
			TaiNs = (UtcMs * 1000000ULL) + 37000000000ULL;
		}
		else
		{
			TaiNs = FAbuClockRuntimeBridge::Get().NowTaiNanoseconds();
		}
		AbuClockCFrameSnapshot Snap{};
		FAbuClockRuntimeBridge::Get().SynthesizeFromTaiNs(TaiNs, FpsNum, FpsDen, bDropFrame, Snap);
		BcdTimecode = Snap.bcd_timecode;
		SubframePhase = Snap.phase;
		SmpteString = FAbuClockRuntimeBridge::FormatSmpteString(Snap.hours, Snap.minutes, Snap.seconds, Snap.frames, Snap.drop_frame != 0, Snap.phase);
	}

	PushSynchronizedCameraFrame(
		XCm, YCm, ZCm,
		PitchDeg, YawDeg, RollDeg,
		FocalLengthMm, FocusDistanceCm,
		0.0, 0.0,
		TaiNs, BcdTimecode, SmpteString, SubframePhase,
		FpsNum, FpsDen, bDropFrame,
		TEXT("FREED_LOCKED"),
		bIsD2 ? TEXT("FreeD-TC 0xD2 (41B)") : (Size >= 37 ? TEXT("FreeD 0xD1 (37B)") : TEXT("FreeD 0xD1 (29B)"))
	);
}

void FAbuXRLiveLinkSource::ProcessOpenTrackIOPacket(const uint8* Data, int32 Size)
{
	const uint32 PayloadLen = ReadUInt32BE(&Data[9]);
	const int32 SafeLen = FMath::Min<int32>(Size - 17, static_cast<int32>(PayloadLen));
	if (SafeLen <= 0)
	{
		return;
	}

	TArray<uint8> JsonBytes;
	JsonBytes.Append(&Data[17], SafeLen);
	JsonBytes.Add(0);
	const FString JsonStr = UTF8_TO_TCHAR(reinterpret_cast<const char*>(JsonBytes.GetData()));

	TSharedPtr<FJsonObject> RootObj;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonStr);
	if (!FJsonSerializer::Deserialize(Reader, RootObj) || !RootObj.IsValid())
	{
		return;
	}

	double XCm = 0.0, YCm = 0.0, ZCm = 0.0;
	double PitchDeg = 0.0, YawDeg = 0.0, RollDeg = 0.0;

	const TArray<TSharedPtr<FJsonValue>>* TransformsArray = nullptr;
	if (RootObj->TryGetArrayField(TEXT("transforms"), TransformsArray) && TransformsArray->Num() > 0)
	{
		const TSharedPtr<FJsonObject> TransformObj = (*TransformsArray)[0]->AsObject();
		if (TransformObj.IsValid())
		{
			const TSharedPtr<FJsonObject>* TransObj = nullptr;
			if (TransformObj->TryGetObjectField(TEXT("translation"), TransObj) && TransObj->IsValid())
			{
				XCm = (*TransObj)->GetNumberField(TEXT("x")) * 100.0;
				YCm = (*TransObj)->GetNumberField(TEXT("y")) * 100.0;
				ZCm = (*TransObj)->GetNumberField(TEXT("z")) * 100.0;
			}
			const TSharedPtr<FJsonObject>* RotObj = nullptr;
			if (TransformObj->TryGetObjectField(TEXT("rotation"), RotObj) && RotObj->IsValid())
			{
				PitchDeg = (*RotObj)->GetNumberField(TEXT("pitch"));
				YawDeg = (*RotObj)->GetNumberField(TEXT("yaw"));
				RollDeg = (*RotObj)->GetNumberField(TEXT("roll"));
			}
		}
	}

	double FocalLengthMm = 24.0;
	double FocusDistanceCm = 150.0;
	double K1Val = 0.0, K2Val = 0.0;
	const TSharedPtr<FJsonObject>* LensObj = nullptr;
	if (RootObj->TryGetObjectField(TEXT("lens"), LensObj) && LensObj->IsValid())
	{
		(*LensObj)->TryGetNumberField(TEXT("focalLength"), FocalLengthMm);
		double FocusM = 1.5;
		if ((*LensObj)->TryGetNumberField(TEXT("focusDistance"), FocusM))
		{
			FocusDistanceCm = FocusM * 100.0;
		}
		(*LensObj)->TryGetNumberField(TEXT("k1"), K1Val);
		(*LensObj)->TryGetNumberField(TEXT("k2"), K2Val);
	}

	int32 FpsNum = 30000;
	int32 FpsDen = 1001;
	bool bDropFrame = true;
	if (SavedSettings.IsValid())
	{
		FpsNum = SavedSettings->FrameRateNumerator;
		FpsDen = SavedSettings->FrameRateDenominator;
		bDropFrame = SavedSettings->bDropFrame;
	}

	uint64 TaiNs = FAbuClockRuntimeBridge::Get().NowTaiNanoseconds();
	uint32 BcdTimecode = 0;
	FString SmpteString;
	double SubframePhase = 0.0;
	FString LockState = TEXT("OPENTRACKIO_PTP");

	const TSharedPtr<FJsonObject>* TimingObj = nullptr;
	if (RootObj->TryGetObjectField(TEXT("timing"), TimingObj) && TimingObj->IsValid())
	{
		FString TaiNsStr;
		double TaiNsNum = 0.0;
		if ((*TimingObj)->TryGetStringField(TEXT("taiNsStr"), TaiNsStr) && !TaiNsStr.IsEmpty())
		{
			TaiNs = FCString::Strtoui64(*TaiNsStr, nullptr, 10);
		}
		else if ((*TimingObj)->TryGetNumberField(TEXT("taiNs"), TaiNsNum) && TaiNsNum > 0.0)
		{
			TaiNs = static_cast<uint64>(TaiNsNum);
		}
		double BcdNum = 0.0;
		if ((*TimingObj)->TryGetNumberField(TEXT("bcdTimecode"), BcdNum))
		{
			BcdTimecode = static_cast<uint32>(BcdNum);
		}
		(*TimingObj)->TryGetStringField(TEXT("smpteTimecode"), SmpteString);
		(*TimingObj)->TryGetNumberField(TEXT("subframePhase"), SubframePhase);
		(*TimingObj)->TryGetStringField(TEXT("clockLockState"), LockState);

		const TSharedPtr<FJsonObject>* RateObj = nullptr;
		if (((*TimingObj)->TryGetObjectField(TEXT("sampleRate"), RateObj) || (*TimingObj)->TryGetObjectField(TEXT("frameRate"), RateObj)) && RateObj->IsValid())
		{
			(*RateObj)->TryGetNumberField(TEXT("num"), FpsNum);
			if (!(*RateObj)->TryGetNumberField(TEXT("denom"), FpsDen))
			{
				(*RateObj)->TryGetNumberField(TEXT("den"), FpsDen);
			}
			(*RateObj)->TryGetBoolField(TEXT("dropFrame"), bDropFrame);
		}
	}

	if (SmpteString.IsEmpty() || BcdTimecode == 0)
	{
		AbuClockCFrameSnapshot Snap{};
		FAbuClockRuntimeBridge::Get().SynthesizeFromTaiNs(TaiNs, FpsNum, FpsDen, bDropFrame, Snap);
		BcdTimecode = Snap.bcd_timecode;
		SubframePhase = Snap.phase;
		SmpteString = FAbuClockRuntimeBridge::FormatSmpteString(Snap.hours, Snap.minutes, Snap.seconds, Snap.frames, Snap.drop_frame != 0, Snap.phase);
	}

	bool bLeverArm = false, bOrigin = false, bPitchOffset = false;
	RootObj->TryGetBoolField(TEXT("leverArmApplied"), bLeverArm);
	RootObj->TryGetBoolField(TEXT("originApplied"), bOrigin);
	RootObj->TryGetBoolField(TEXT("pitchOffsetApplied"), bPitchOffset);
	const bool bOffsetsApplied = (bLeverArm || bOrigin || bPitchOffset);

	PushSynchronizedCameraFrame(
		XCm, YCm, ZCm,
		PitchDeg, YawDeg, RollDeg,
		FocalLengthMm, FocusDistanceCm,
		K1Val, K2Val,
		TaiNs, BcdTimecode, SmpteString, SubframePhase,
		FpsNum, FpsDen, bDropFrame,
		LockState,
		TEXT("OpenTrackIO (OTrk)"),
		bOffsetsApplied
	);
}

void FAbuXRLiveLinkSource::ProcessJsonPacket(const FString& PacketData, const FString& ProtocolLabel)
{
	TSharedPtr<FJsonObject> JsonObject;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(PacketData);

	if (!FJsonSerializer::Deserialize(Reader, JsonObject) || !JsonObject.IsValid())
	{
		return;
	}

	const TArray<TSharedPtr<FJsonValue>>* TranslationArray = nullptr;
	const TArray<TSharedPtr<FJsonValue>>* RotationArray = nullptr;
	if (!JsonObject->TryGetArrayField(TEXT("translation"), TranslationArray) ||
		!JsonObject->TryGetArrayField(TEXT("rotation"), RotationArray) ||
		TranslationArray->Num() < 3 || RotationArray->Num() < 3)
	{
		return;
	}

	const double XCm = (*TranslationArray)[0]->AsNumber() * 100.0;
	const double YCm = (*TranslationArray)[1]->AsNumber() * 100.0;
	const double ZCm = (*TranslationArray)[2]->AsNumber() * 100.0;

	const double PitchDeg = (*RotationArray)[0]->AsNumber();
	const double YawDeg = (*RotationArray)[1]->AsNumber();
	const double RollDeg = (*RotationArray)[2]->AsNumber();

	double FocalLength = 24.0;
	JsonObject->TryGetNumberField(TEXT("focalLength"), FocalLength);

	double K1 = 0.0;
	JsonObject->TryGetNumberField(TEXT("k1"), K1);

	double K2 = 0.0;
	JsonObject->TryGetNumberField(TEXT("k2"), K2);

	int32 FpsNum = 30000;
	int32 FpsDen = 1001;
	bool bDropFrame = true;
	if (SavedSettings.IsValid())
	{
		FpsNum = SavedSettings->FrameRateNumerator;
		FpsDen = SavedSettings->FrameRateDenominator;
		bDropFrame = SavedSettings->bDropFrame;
	}

	JsonObject->TryGetNumberField(TEXT("fpsNum"), FpsNum);
	JsonObject->TryGetNumberField(TEXT("fpsDen"), FpsDen);
	JsonObject->TryGetBoolField(TEXT("dropFrame"), bDropFrame);

	uint64 TaiNs = 0;
	FString TaiNsStr;
	double TaiNsDouble = 0.0;
	if (JsonObject->TryGetStringField(TEXT("taiNsStr"), TaiNsStr) && !TaiNsStr.IsEmpty())
	{
		TaiNs = FCString::Strtoui64(*TaiNsStr, nullptr, 10);
	}
	else if (JsonObject->TryGetNumberField(TEXT("taiNs"), TaiNsDouble) && TaiNsDouble > 0.0)
	{
		TaiNs = static_cast<uint64>(TaiNsDouble);
	}
	else
	{
		double UtcSec = 0.0;
		if (JsonObject->TryGetNumberField(TEXT("timestamp"), UtcSec) && UtcSec > 0.0)
		{
			TaiNs = static_cast<uint64>(UtcSec * 1e9) + 37000000000ULL;
		}
		else
		{
			TaiNs = FAbuClockRuntimeBridge::Get().NowTaiNanoseconds();
		}
	}

	uint32 BcdTimecode = 0;
	double BcdDouble = 0.0;
	if (JsonObject->TryGetNumberField(TEXT("bcdTimecode"), BcdDouble))
	{
		BcdTimecode = static_cast<uint32>(BcdDouble);
	}

	FString SmpteString;
	JsonObject->TryGetStringField(TEXT("smpteTimecode"), SmpteString);

	double SubframePhase = 0.0;
	JsonObject->TryGetNumberField(TEXT("subframePhase"), SubframePhase);

	FString LockState = TEXT("LOCKED");
	JsonObject->TryGetStringField(TEXT("clockLockState"), LockState);

	if (SmpteString.IsEmpty() || BcdTimecode == 0)
	{
		AbuClockCFrameSnapshot Snap{};
		FAbuClockRuntimeBridge::Get().SynthesizeFromTaiNs(TaiNs, FpsNum, FpsDen, bDropFrame, Snap);
		BcdTimecode = Snap.bcd_timecode;
		SubframePhase = Snap.phase;
		SmpteString = FAbuClockRuntimeBridge::FormatSmpteString(Snap.hours, Snap.minutes, Snap.seconds, Snap.frames, Snap.drop_frame != 0, Snap.phase);
	}

	bool bLeverArm = false, bOrigin = false, bPitchOffset = false;
	JsonObject->TryGetBoolField(TEXT("leverArmApplied"), bLeverArm);
	JsonObject->TryGetBoolField(TEXT("originApplied"), bOrigin);
	JsonObject->TryGetBoolField(TEXT("pitchOffsetApplied"), bPitchOffset);
	const bool bOffsetsApplied = (bLeverArm || bOrigin || bPitchOffset);

	PushSynchronizedCameraFrame(
		XCm, YCm, ZCm,
		PitchDeg, YawDeg, RollDeg,
		FocalLength, 150.0,
		K1, K2,
		TaiNs, BcdTimecode, SmpteString, SubframePhase,
		FpsNum, FpsDen, bDropFrame,
		LockState,
		ProtocolLabel,
		bOffsetsApplied
	);
}

void FAbuXRLiveLinkSource::PushSynchronizedCameraFrame(
	double XCm,
	double YCm,
	double ZCm,
	double PitchDeg,
	double YawDeg,
	double RollDeg,
	double FocalLengthMm,
	double FocusDistanceCm,
	double K1Val,
	double K2Val,
	uint64 TaiNs,
	uint32 BcdTimecode,
	const FString& SmpteString,
	double SubframePhase,
	int32 FpsNum,
	int32 FpsDen,
	bool bDropFrame,
	const FString& LockState,
	const FString& ProtocolLabel,
	bool bOffsetsApplied)
{
	if (!LiveLinkClient)
	{
		return;
	}

	const int64 NewPacketCount = ++TotalReceivedPackets;
	const double NowWallSec = FPlatformTime::Seconds();
	LastPacketPlatformSeconds.Store(NowWallSec);

	if (!bSubjectRegistered)
	{
		FLiveLinkStaticDataStruct StaticData(FLiveLinkCameraStaticData::StaticStruct());
		FLiveLinkCameraStaticData& CameraStaticData = *StaticData.Cast<FLiveLinkCameraStaticData>();
		CameraStaticData.bIsRotationSupported = true;
		CameraStaticData.bIsLocationSupported = true;
		CameraStaticData.bIsFocalLengthSupported = true;
		CameraStaticData.bIsFocusDistanceSupported = true;
		CameraStaticData.bIsApertureSupported = true;

		LiveLinkClient->PushSubjectStaticData_AnyThread({ SourceGuid, SubjectName }, ULiveLinkCameraRole::StaticClass(), MoveTemp(StaticData));
		bSubjectRegistered = true;
	}

	FLiveLinkFrameDataStruct FrameData(FLiveLinkCameraFrameData::StaticStruct());
	FLiveLinkCameraFrameData& CameraFrameData = *FrameData.Cast<FLiveLinkCameraFrameData>();

	CameraFrameData.Transform = FTransform(FRotator(PitchDeg, YawDeg, RollDeg), FVector(XCm, YCm, ZCm));
	CameraFrameData.FocusDistance = static_cast<float>(FocusDistanceCm);

	double FinalFocalLength = FocalLengthMm;
	if (SavedSettings.IsValid())
	{
		TWeakObjectPtr<UAbuXRLiveLinkSourceSettings> WeakSettings = SavedSettings;
		const FString BcdHex = FString::Printf(TEXT("0x%08X"), BcdTimecode);
		AsyncTask(ENamedThreads::GameThread, [WeakSettings, FocalLengthMm, K1Val, K2Val, ProtocolLabel, SmpteString, BcdHex, TaiNs, SubframePhase, LockState, NewPacketCount, NowWallSec, bOffsetsApplied]()
		{
			if (UAbuXRLiveLinkSourceSettings* SettingsObj = WeakSettings.Get())
			{
				SettingsObj->LiveFocalLength = static_cast<float>(FocalLengthMm);
				SettingsObj->K1 = static_cast<float>(K1Val);
				SettingsObj->K2 = static_cast<float>(K2Val);
				SettingsObj->ActiveProtocol = ProtocolLabel;
				SettingsObj->LiveSmpteTimecode = SmpteString;
				SettingsObj->LiveBcdTimecodeHex = BcdHex;
				SettingsObj->LiveTaiNanoseconds = static_cast<int64>(TaiNs);
				SettingsObj->LiveSubframePhase = static_cast<float>(SubframePhase);
				SettingsObj->ClockLockState = LockState;
				SettingsObj->ReceivedPacketCount = NewPacketCount;
				SettingsObj->LastPacketWallTimeSec = NowWallSec;
				SettingsObj->bUpstreamOffsetsApplied = bOffsetsApplied;
			}
		});

		if (!SavedSettings->bUseLiveFocalLength)
		{
			FinalFocalLength = SavedSettings->FocalLengthOverride;
		}
	}

	CameraFrameData.FocalLength = static_cast<float>(FinalFocalLength);
	CameraFrameData.WorldTime = FLiveLinkWorldTime(NowWallSec);

	// Construct exact FQualifiedFrameTime for Unreal TimecodeSynchronizer / Composure / Sequencer
	const FTimecode DecodedTc = FAbuClockRuntimeBridge::DecodeBcdTimecode(BcdTimecode, bDropFrame);
	const FFrameRate Rate(FMath::Max(1, FpsNum), FMath::Max(1, FpsDen));
	const FFrameNumber FrameNum = DecodedTc.ToFrameNumber(Rate);
	const FFrameTime FrameTimeWithSubframe(FrameNum, static_cast<float>(FMath::Clamp(SubframePhase, 0.0, 0.999999)));
	CameraFrameData.MetaData.SceneTime = FQualifiedFrameTime(FrameTimeWithSubframe, Rate);

	CameraFrameData.MetaData.StringMetaData.Add(TEXT("SmpteTimecode"), SmpteString);
	CameraFrameData.MetaData.StringMetaData.Add(TEXT("BcdTimecode"), FString::Printf(TEXT("0x%08X"), BcdTimecode));
	CameraFrameData.MetaData.StringMetaData.Add(TEXT("TaiNanoseconds"), FString::Printf(TEXT("%llu"), static_cast<unsigned long long>(TaiNs)));
	CameraFrameData.MetaData.StringMetaData.Add(TEXT("SubframePhase"), FString::SanitizeFloat(SubframePhase));
	CameraFrameData.MetaData.StringMetaData.Add(TEXT("ClockLockState"), LockState);
	CameraFrameData.MetaData.StringMetaData.Add(TEXT("Protocol"), ProtocolLabel);
	CameraFrameData.MetaData.StringMetaData.Add(TEXT("K1"), FString::SanitizeFloat(K1Val));
	CameraFrameData.MetaData.StringMetaData.Add(TEXT("K2"), FString::SanitizeFloat(K2Val));
	CameraFrameData.MetaData.StringMetaData.Add(TEXT("UpstreamOffsetsApplied"), bOffsetsApplied ? TEXT("true") : TEXT("false"));

	LiveLinkClient->PushSubjectFrameData_AnyThread({ SourceGuid, SubjectName }, MoveTemp(FrameData));
}
