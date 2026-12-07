#include "AbuXRLiveLinkSourceFactory.h"
#include "AbuXRLiveLinkSource.h"
#include "SAbuXRLiveLinkSourceFactory.h"

#define LOCTEXT_NAMESPACE "AbuXRLiveLinkSourceFactory"

FText UAbuXRLiveLinkSourceFactory::GetSourceDisplayName() const
{
	return LOCTEXT("SourceDisplayName", "Abu XR Live Link");
}

FText UAbuXRLiveLinkSourceFactory::GetSourceTooltip() const
{
	return LOCTEXT("SourceTooltip", "Receive 6DoF camera tracking, lens intrinsics, and Abu Clock SMPTE ST 2059 timecode from Abu XR Desktop (UDP 8081) or iOS (UDP 8080).");
}

UAbuXRLiveLinkSourceFactory::EMenuType UAbuXRLiveLinkSourceFactory::GetMenuType() const
{
#if WITH_EDITOR
	return EMenuType::SubPanel;
#else
	return EMenuType::MenuEntry;
#endif
}

TSharedPtr<SWidget> UAbuXRLiveLinkSourceFactory::BuildCreationPanel(FOnLiveLinkSourceCreated OnLiveLinkSourceCreated) const
{
#if WITH_EDITOR
	return SNew(SAbuXRLiveLinkSourceFactory)
		.OnConnectionSettingsAccepted(FOnAbuXRConnectionSettingsAccepted::CreateUObject(this, &UAbuXRLiveLinkSourceFactory::CreateSourceFromSettings, OnLiveLinkSourceCreated));
#else
	return nullptr;
#endif
}

TSharedPtr<ILiveLinkSource> UAbuXRLiveLinkSourceFactory::CreateSource(const FString& ConnectionString) const
{
	FAbuXRConnectionSettings ConnectionSettings;
	if (!ConnectionString.IsEmpty())
	{
		if (ConnectionString.TrimStartAndEnd().StartsWith(TEXT("(")))
		{
			FAbuXRConnectionSettings::StaticStruct()->ImportText(*ConnectionString, &ConnectionSettings, nullptr, PPF_None, GLog, TEXT("UAbuXRLiveLinkSourceFactory"));
		}
		else
		{
			const int32 ParsedPort = FCString::Atoi(*ConnectionString);
			if (ParsedPort >= 1024 && ParsedPort <= 65535)
			{
				ConnectionSettings.UDPPort = ParsedPort;
			}
		}
	}

	return MakeShared<FAbuXRLiveLinkSource>(ConnectionSettings);
}

void UAbuXRLiveLinkSourceFactory::CreateSourceFromSettings(FAbuXRConnectionSettings InConnectionSettings, FOnLiveLinkSourceCreated OnSourceCreated) const
{
	FString ConnectionString;
	FAbuXRConnectionSettings::StaticStruct()->ExportText(ConnectionString, &InConnectionSettings, nullptr, nullptr, PPF_None, nullptr);

	TSharedPtr<FAbuXRLiveLinkSource> SharedPtr = MakeShared<FAbuXRLiveLinkSource>(InConnectionSettings);
	OnSourceCreated.ExecuteIfBound(SharedPtr, MoveTemp(ConnectionString));
}

#undef LOCTEXT_NAMESPACE
