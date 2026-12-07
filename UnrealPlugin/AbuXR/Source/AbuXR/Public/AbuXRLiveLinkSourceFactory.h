#pragma once

#include "CoreMinimal.h"
#include "LiveLinkSourceFactory.h"
#include "AbuXRLiveLinkSource.h"

// Standard Unreal reflection header
#include "AbuXRLiveLinkSourceFactory.generated.h"

UCLASS()
class ABUXR_API UAbuXRLiveLinkSourceFactory : public ULiveLinkSourceFactory
{
	GENERATED_BODY()

public:
	virtual FText GetSourceDisplayName() const override;
	virtual FText GetSourceTooltip() const override;

	virtual EMenuType GetMenuType() const override;
	virtual TSharedPtr<SWidget> BuildCreationPanel(FOnLiveLinkSourceCreated OnLiveLinkSourceCreated) const override;
	virtual TSharedPtr<ILiveLinkSource> CreateSource(const FString& ConnectionString) const override;

private:
	void CreateSourceFromSettings(FAbuXRConnectionSettings InConnectionSettings, FOnLiveLinkSourceCreated OnSourceCreated) const;
};
