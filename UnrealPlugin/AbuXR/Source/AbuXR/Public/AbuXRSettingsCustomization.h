#pragma once

#if WITH_EDITOR

#include "CoreMinimal.h"
#include "IDetailCustomization.h"
#include "Input/Reply.h"
#include "Styling/SlateColor.h"
#include "UObject/WeakObjectPtr.h"

class IDetailLayoutBuilder;
class UAbuXRLiveLinkSourceSettings;

/**
 * FAbuXRSettingsCustomization
 *
 * Custom Slate Details Panel header for UAbuXRLiveLinkSourceSettings in the Unreal Engine 5
 * Live Link panel. Renders:
 *  - Live Abu Clock SMPTE ST 12-1 / ST 2059-2 Timecode HUD banner + sub-frame phase progress bar
 *  - Active wire protocol, clock lock badge, and real-time UDP Stream Heartbeat / Stale indicator
 *  - 1-Click "[Configure UE5 TimecodeProvider & Genlock]" button with FSlateNotificationManager toast
 *  - Collapsible Quick Start Virtual Production Setup Guide
 */
class FAbuXRSettingsCustomization : public IDetailCustomization
{
public:
	static TSharedRef<IDetailCustomization> MakeInstance();

	// IDetailCustomization interface
	virtual void CustomizeDetails(IDetailLayoutBuilder& DetailBuilder) override;

private:
	FReply OnConfigureEngineTimecodeClicked();
	FText GetLiveTimecodeText() const;
	FText GetProtocolAndLockText() const;
	FText GetStreamHealthText() const;
	FSlateColor GetStreamHealthColor() const;
	FText GetOneClickButtonText() const;
	TOptional<float> GetSubframePhaseValue() const;

	TWeakObjectPtr<UAbuXRLiveLinkSourceSettings> EditingSettings;
};

#endif // WITH_EDITOR
