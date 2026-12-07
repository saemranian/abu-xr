// Copyright Antigravity. All Rights Reserved.

#include "Modules/ModuleManager.h"
#include "AbuXRLiveLinkSource.h"

#if WITH_EDITOR
#include "PropertyEditorModule.h"
#include "AbuXRSettingsCustomization.h"
#endif

class FAbuXRModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
#if WITH_EDITOR
		FPropertyEditorModule& PropertyModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
		PropertyModule.RegisterCustomClassLayout(
			UAbuXRLiveLinkSourceSettings::StaticClass()->GetFName(),
			FOnGetDetailCustomizationInstance::CreateStatic(&FAbuXRSettingsCustomization::MakeInstance)
		);
		PropertyModule.NotifyCustomizationModuleChanged();
#endif
	}

	virtual void ShutdownModule() override
	{
#if WITH_EDITOR
		if (FModuleManager::Get().IsModuleLoaded("PropertyEditor"))
		{
			FPropertyEditorModule& PropertyModule = FModuleManager::GetModuleChecked<FPropertyEditorModule>("PropertyEditor");
			PropertyModule.UnregisterCustomClassLayout(UAbuXRLiveLinkSourceSettings::StaticClass()->GetFName());
		}
#endif
	}
};

IMPLEMENT_MODULE(FAbuXRModule, AbuXR)
