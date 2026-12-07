#include "SAbuXRLiveLinkSourceFactory.h"

#if WITH_EDITOR

#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SButton.h"
#include "Styling/AppStyle.h"

#define LOCTEXT_NAMESPACE "SAbuXRLiveLinkSourceFactory"

void SAbuXRLiveLinkSourceFactory::Construct(const FArguments& Args)
{
	OnConnectionSettingsAccepted = Args._OnConnectionSettingsAccepted;

	ConnectionSettings.BindIPAddress = TEXT("0.0.0.0");
	ConnectionSettings.UDPPort = 8081;
	ConnectionSettings.SubjectName = FName(TEXT("AbuXR"));

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder"))
		.Padding(FMargin(10.0f))
		[
			SNew(SVerticalBox)

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(STextBlock)
				.Text(LOCTEXT("PanelTitle", "Abu XR Live Link Connection"))
				.Font(FAppStyle::GetFontStyle("BoldFont"))
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 8.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				.Padding(0.0f, 0.0f, 4.0f, 0.0f)
				[
					SNew(SButton)
					.HAlign(HAlign_Center)
					.ToolTipText(LOCTEXT("PresetDesktopTip", "Use UDP Port 8081 forwarded by Abu XR Desktop Workstation."))
					.OnClicked(this, &SAbuXRLiveLinkSourceFactory::OnPresetDesktopClicked)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("PresetDesktopBtn", "Desktop Forwarder (8081)"))
					]
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1.0f)
				.Padding(4.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton)
					.HAlign(HAlign_Center)
					.ToolTipText(LOCTEXT("PresetIOSTip", "Use UDP Port 8080 when streaming directly from Abu XR iOS."))
					.OnClicked(this, &SAbuXRLiveLinkSourceFactory::OnPresetDirectIOSClicked)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("PresetIOSBtn", "Direct iOS (8080)"))
					]
				]
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 3.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(0.42f)
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("BindIPLabel", "Bind IP"))
				]
				+ SHorizontalBox::Slot()
				.FillWidth(0.58f)
				[
					SAssignNew(BindIPTextBox, SEditableTextBox)
					.Text(FText::FromString(ConnectionSettings.BindIPAddress))
				]
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 3.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(0.42f)
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("PortLabel", "UDP Port"))
				]
				+ SHorizontalBox::Slot()
				.FillWidth(0.58f)
				[
					SAssignNew(PortTextBox, SEditableTextBox)
					.Text(FText::AsNumber(ConnectionSettings.UDPPort, &FNumberFormattingOptions::DefaultNoGrouping()))
				]
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(0.0f, 3.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(0.42f)
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("SubjectLabel", "Subject Name"))
				]
				+ SHorizontalBox::Slot()
				.FillWidth(0.58f)
				[
					SAssignNew(SubjectTextBox, SEditableTextBox)
					.Text(FText::FromName(ConnectionSettings.SubjectName))
				]
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.HAlign(HAlign_Right)
			.Padding(0.0f, 10.0f, 0.0f, 0.0f)
			[
				SNew(SButton)
				.ContentPadding(FMargin(12.0f, 4.0f))
				.OnClicked(this, &SAbuXRLiveLinkSourceFactory::OnAddSourceClicked)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("AddBtn", "Add Abu XR Source"))
					.Font(FAppStyle::GetFontStyle("BoldFont"))
				]
			]
		]
	];
}

FReply SAbuXRLiveLinkSourceFactory::OnPresetDesktopClicked()
{
	if (PortTextBox.IsValid())
	{
		PortTextBox->SetText(FText::FromString(TEXT("8081")));
	}
	return FReply::Handled();
}

FReply SAbuXRLiveLinkSourceFactory::OnPresetDirectIOSClicked()
{
	if (PortTextBox.IsValid())
	{
		PortTextBox->SetText(FText::FromString(TEXT("8080")));
	}
	return FReply::Handled();
}

FReply SAbuXRLiveLinkSourceFactory::OnAddSourceClicked()
{
	const FString IPText = BindIPTextBox.IsValid() ? BindIPTextBox->GetText().ToString().TrimStartAndEnd() : TEXT("0.0.0.0");
	const FString PortText = PortTextBox.IsValid() ? PortTextBox->GetText().ToString().TrimStartAndEnd() : TEXT("8081");
	const FString SubjectText = SubjectTextBox.IsValid() ? SubjectTextBox->GetText().ToString().TrimStartAndEnd() : TEXT("AbuXR");

	ConnectionSettings.BindIPAddress = IPText.IsEmpty() ? TEXT("0.0.0.0") : IPText;
	const int32 ParsedPort = FCString::Atoi(*PortText);
	ConnectionSettings.UDPPort = FMath::Clamp(ParsedPort > 0 ? ParsedPort : 8081, 1024, 65535);
	ConnectionSettings.SubjectName = SubjectText.IsEmpty() ? FName(TEXT("AbuXR")) : FName(*SubjectText);

	OnConnectionSettingsAccepted.ExecuteIfBound(ConnectionSettings);
	return FReply::Handled();
}

#undef LOCTEXT_NAMESPACE

#endif // WITH_EDITOR
