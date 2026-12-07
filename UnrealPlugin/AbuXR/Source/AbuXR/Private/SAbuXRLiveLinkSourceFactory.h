#pragma once

#if WITH_EDITOR

#include "CoreMinimal.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"
#include "AbuXRLiveLinkSource.h"

DECLARE_DELEGATE_OneParam(FOnAbuXRConnectionSettingsAccepted, FAbuXRConnectionSettings);

class SAbuXRLiveLinkSourceFactory : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAbuXRLiveLinkSourceFactory) {}
		SLATE_EVENT(FOnAbuXRConnectionSettingsAccepted, OnConnectionSettingsAccepted)
	SLATE_END_ARGS()

	void Construct(const FArguments& Args);

private:
	FReply OnPresetDesktopClicked();
	FReply OnPresetDirectIOSClicked();
	FReply OnAddSourceClicked();

	FAbuXRConnectionSettings ConnectionSettings;
	FOnAbuXRConnectionSettingsAccepted OnConnectionSettingsAccepted;

	TSharedPtr<class SEditableTextBox> BindIPTextBox;
	TSharedPtr<class SEditableTextBox> PortTextBox;
	TSharedPtr<class SEditableTextBox> SubjectTextBox;
};

#endif // WITH_EDITOR
