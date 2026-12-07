#include "AbuXRSettingsCustomization.h"

#if WITH_EDITOR

#include "AbuXRLiveLinkSource.h"
#include "DetailLayoutBuilder.h"
#include "DetailCategoryBuilder.h"
#include "DetailWidgetRow.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Framework/Notifications/NotificationManager.h"
#include "Widgets/Notifications/SNotificationList.h"
#include "Styling/AppStyle.h"

#define LOCTEXT_NAMESPACE "AbuXRSettingsCustomization"

TSharedRef<IDetailCustomization> FAbuXRSettingsCustomization::MakeInstance()
{
	return MakeShareable(new FAbuXRSettingsCustomization());
}

void FAbuXRSettingsCustomization::CustomizeDetails(IDetailLayoutBuilder& DetailBuilder)
{
	TArray<TWeakObjectPtr<UObject>> Objects;
	DetailBuilder.GetObjectsBeingCustomized(Objects);
	if (Objects.Num() > 0)
	{
		EditingSettings = Cast<UAbuXRLiveLinkSourceSettings>(Objects[0].Get());
	}

	IDetailCategoryBuilder& HeaderCategory = DetailBuilder.EditCategory(
		TEXT("00 | Abu XR & Abu Clock Studio HUD"),
		LOCTEXT("AbuXRHudCategory", "Abu XR & Abu Clock Studio HUD"),
		ECategoryPriority::Important
	);

	// 1. Live SMPTE Timecode, Stream Heartbeat & Sub-Frame Phase Banner
	HeaderCategory.AddCustomRow(LOCTEXT("LiveTimecodeRowFilter", "Abu XR Clock Live SMPTE Timecode"))
	.WholeRowContent()
	[
		SNew(SBorder)
		.BorderImage(FAppStyle::GetBrush("ToolPanel.DarkGroupBorder"))
		.Padding(FMargin(10.0f, 8.0f))
		[
			SNew(SVerticalBox)

			// Title + Protocol/Lock Status
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 4.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("HudHeaderLabel", "ABU XR • ABU CLOCK ST 2059-2 MASTER TIMECODE"))
					.Font(IDetailLayoutBuilder::GetDetailFontBold())
					.ColorAndOpacity(FLinearColor(0.0f, 0.90f, 1.0f, 1.0f))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(this, &FAbuXRSettingsCustomization::GetProtocolAndLockText)
					.Font(IDetailLayoutBuilder::GetDetailFont())
					.ColorAndOpacity(FLinearColor(0.0f, 0.90f, 0.46f, 1.0f))
				]
			]

			// Large Monospace Timecode Readout
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 2.0f, 0.0f, 4.0f)
			[
				SNew(STextBlock)
				.Text(this, &FAbuXRSettingsCustomization::GetLiveTimecodeText)
				.Font(FCoreStyle::GetDefaultFontStyle("Mono", 16))
				.ColorAndOpacity(FLinearColor::White)
			]

			// Sub-Frame Phase Progress Bar
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 2.0f, 0.0f, 6.0f)
			[
				SNew(SBox)
				.HeightOverride(6.0f)
				[
					SNew(SProgressBar)
					.Percent(this, &FAbuXRSettingsCustomization::GetSubframePhaseValue)
					.FillColorAndOpacity(FLinearColor(0.0f, 0.90f, 1.0f, 1.0f))
				]
			]

			// Live UDP Stream Heartbeat / Stale Status & Packet Counter
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(STextBlock)
				.Text(this, &FAbuXRSettingsCustomization::GetStreamHealthText)
				.Font(IDetailLayoutBuilder::GetDetailFontBold())
				.ColorAndOpacity(this, &FAbuXRSettingsCustomization::GetStreamHealthColor)
			]

			// 1-Click Configure Engine TimecodeProvider & CustomTimeStep Button
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 2.0f, 0.0f, 6.0f)
			[
				SNew(SButton)
				.HAlign(HAlign_Center)
				.ContentPadding(FMargin(8.0f, 5.0f))
				.ToolTipText(LOCTEXT(
					"OneClickConfigTooltip",
					"Automatically assigns UAbuClockTimecodeProvider and UAbuClockCustomTimeStep to Unreal Engine with matching FPS and Drop-Frame settings."
				))
				.OnClicked(this, &FAbuXRSettingsCustomization::OnConfigureEngineTimecodeClicked)
				[
					SNew(STextBlock)
					.Text(this, &FAbuXRSettingsCustomization::GetOneClickButtonText)
					.Font(IDetailLayoutBuilder::GetDetailFontBold())
				]
			]

			// Collapsible Quick Start Virtual Production Setup Guide
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 4.0f, 0.0f, 0.0f)
			[
				SNew(SExpandableArea)
				.AreaTitle(LOCTEXT("QuickGuideAreaTitle", "Quick Start Virtual Production & AR Setup Guide"))
				.InitiallyCollapsed(true)
				.Padding(FMargin(8.0f, 6.0f))
				.BodyContent()
				[
					SNew(STextBlock)
					.AutoWrapText(true)
					.Font(IDetailLayoutBuilder::GetDetailFont())
					.Text(LOCTEXT(
						"QuickGuideBodyText",
						"1. Click 'Configure UE5 TimecodeProvider & Genlock (1-Click)' above to lock UE 5.9's global Timecode & Render Loop to Abu Clock.\n"
						"2. Select your CineCameraActor in the Level Outliner -> Add Component -> 'LiveLinkComponentController'.\n"
						"3. Set Subject Representation to 'AbuXR' (Camera Role). Focal Length, Aperture, and 6DoF Pose will stream at 60-120Hz with deterministic SMPTE SceneTime.\n"
						"4. Port Topology: Use UDP 8081 when receiving forwarded packets from Abu XR Desktop Workstation (recommended), or UDP 8080 when streaming directly from Abu XR iOS."
					))
				]
			]
		]
	];
}

FReply FAbuXRSettingsCustomization::OnConfigureEngineTimecodeClicked()
{
	if (EditingSettings.IsValid())
	{
		EditingSettings->ConfigureEngineTimecodeAndGenlock();

		const FText NotificationText = FText::FromString(FString::Printf(
			TEXT("Abu Clock TimecodeProvider & Genlock CustomTimeStep bound to GEngine (%d/%d fps, %s)"),
			EditingSettings->FrameRateNumerator,
			EditingSettings->FrameRateDenominator,
			EditingSettings->bDropFrame ? TEXT("Drop-Frame") : TEXT("Non-Drop-Frame")
		));

		FNotificationInfo Info(NotificationText);
		Info.bFireAndForget = true;
		Info.FadeInDuration = 0.15f;
		Info.FadeOutDuration = 0.5f;
		Info.ExpireDuration = 4.0f;
		Info.bUseThrobber = false;
		Info.bUseSuccessFailIcons = true;

		TSharedPtr<SNotificationItem> NotificationItem = FSlateNotificationManager::Get().AddNotification(Info);
		if (NotificationItem.IsValid())
		{
			NotificationItem->SetCompletionState(SNotificationItem::CS_Success);
		}
	}
	return FReply::Handled();
}

FText FAbuXRSettingsCustomization::GetLiveTimecodeText() const
{
	if (EditingSettings.IsValid())
	{
		return FText::FromString(FString::Printf(
			TEXT("%s   (%s)"),
			*EditingSettings->LiveSmpteTimecode,
			*EditingSettings->LiveBcdTimecodeHex
		));
	}
	return LOCTEXT("DefaultTcText", "00:00:00;00.00   (0x00000000)");
}

FText FAbuXRSettingsCustomization::GetProtocolAndLockText() const
{
	if (EditingSettings.IsValid())
	{
		return FText::FromString(FString::Printf(
			TEXT("[%s] • %s"),
			*EditingSettings->ClockLockState,
			*EditingSettings->ActiveProtocol
		));
	}
	return LOCTEXT("DefaultLockText", "[WAITING]");
}

FText FAbuXRSettingsCustomization::GetStreamHealthText() const
{
	if (!EditingSettings.IsValid())
	{
		return LOCTEXT("StreamHealthInvalid", "● STREAM OFFLINE");
	}
	if (EditingSettings->ReceivedPacketCount <= 0)
	{
		return FText::FromString(FString::Printf(
			TEXT("● WAITING FOR UDP STREAM ON %s:%d..."),
			*EditingSettings->BindIPAddress,
			EditingSettings->Port
		));
	}
	const double ElapsedSec = FPlatformTime::Seconds() - EditingSettings->LastPacketWallTimeSec;
	const FString OffsetTag = EditingSettings->bUpstreamOffsetsApplied
		? TEXT(" | Upstream Offsets: APPLIED")
		: TEXT("");
	if (ElapsedSec <= 2.0)
	{
		return FText::FromString(FString::Printf(
			TEXT("● STREAM ONLINE • %lld pkts (UDP %d%s)"),
			static_cast<long long>(EditingSettings->ReceivedPacketCount),
			EditingSettings->Port,
			*OffsetTag
		));
	}
	return FText::FromString(FString::Printf(
		TEXT("● STREAM STALE / OFFLINE • Last packet %.1fs ago (%lld pkts)"),
		ElapsedSec,
		static_cast<long long>(EditingSettings->ReceivedPacketCount)
	));
}

FSlateColor FAbuXRSettingsCustomization::GetStreamHealthColor() const
{
	if (!EditingSettings.IsValid() || EditingSettings->ReceivedPacketCount <= 0)
	{
		return FSlateColor(FLinearColor(1.0f, 0.72f, 0.15f, 1.0f)); // Amber waiting
	}
	const double ElapsedSec = FPlatformTime::Seconds() - EditingSettings->LastPacketWallTimeSec;
	if (ElapsedSec <= 2.0)
	{
		return FSlateColor(FLinearColor(0.18f, 0.90f, 0.48f, 1.0f)); // Green online
	}
	return FSlateColor(FLinearColor(1.0f, 0.28f, 0.34f, 1.0f)); // Red stale
}

FText FAbuXRSettingsCustomization::GetOneClickButtonText() const
{
	if (EditingSettings.IsValid() && EditingSettings->bEngineGenlockConfigured)
	{
		return LOCTEXT("OneClickConfigActiveBtnText", "✔ UE5 TimecodeProvider & Genlock Active (Click to Re-Sync)");
	}
	return LOCTEXT("OneClickConfigBtnText", "Configure UE5 TimecodeProvider & Genlock (1-Click)");
}

TOptional<float> FAbuXRSettingsCustomization::GetSubframePhaseValue() const
{
	if (EditingSettings.IsValid())
	{
		return FMath::Clamp(EditingSettings->LiveSubframePhase, 0.0f, 1.0f);
	}
	return 0.0f;
}

#undef LOCTEXT_NAMESPACE

#endif // WITH_EDITOR
