#include "SSurfaceForgePanel.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetThumbnail.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "ContentBrowserModule.h"
#include "Editor.h"
#include "DesktopPlatformModule.h"
#include "IDesktopPlatform.h"
#include "Framework/Application/SlateApplication.h"
#include "Engine/Texture2D.h"
#include "IContentBrowserSingleton.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "ISurfaceProvider.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "Styling/AppStyle.h"
#include "Templates/TypeHash.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "SurfaceDefinition.h"
#include "SurfaceForgeSettings.h"
#include "SurfaceForgeSubsystem.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Input/SSegmentedControl.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"

#include "Framework/Docking/TabManager.h"

#define LOCTEXT_NAMESPACE "SurfaceForgePanel"

const FName SSurfaceForgePanel::TabName("SurfaceForge");
TWeakPtr<SSurfaceForgePanel> SSurfaceForgePanel::Live;

void SSurfaceForgePanel::OpenFor(USurfaceDefinition* Definition)
{
	FGlobalTabmanager::Get()->TryInvokeTab(TabName);
	if (TSharedPtr<SSurfaceForgePanel> Panel = Live.Pin())
	{
		Panel->RefreshDefinitionList();
		Panel->SetActiveDefinition(Definition);
	}
}

namespace SurfacePanel
{
	/** A titled block. Every group in this panel is one, so the eye can find the edges. */
	static TSharedRef<SWidget> Group(const FText& Title, TSharedRef<SWidget> Content)
	{
		return SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush("DetailsView.CategoryTop"))
			.Padding(FMargin(10, 8))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
				[
					SNew(STextBlock).Text(Title)
						.Font(FAppStyle::GetFontStyle("DetailsView.CategoryFontStyle"))
				]
				+ SVerticalBox::Slot().AutoHeight()[ Content ]
			];
	}

	static TSharedRef<SWidget> AdvancedGroup(const FText& Title, TSharedRef<SWidget> Content)
	{
		return SNew(SExpandableArea).InitiallyCollapsed(true).AreaTitle(Title).Padding(8.f).BodyContent()[ Content ];
	}

	static FText StatusLabel(ESurfaceJobStatus Status)
	{
		switch (Status)
		{
		case ESurfaceJobStatus::Queued:    return LOCTEXT("Queued", "queued");
		case ESurfaceJobStatus::Running:   return LOCTEXT("Running", "generating");
		case ESurfaceJobStatus::Succeeded: return LOCTEXT("Done", "waiting for swatch");
		case ESurfaceJobStatus::Failed:    return LOCTEXT("Failed", "failed");
		default:                           return LOCTEXT("Cancelled", "cancelled");
		}
	}

	static FText FinishLabel(ESurfaceMaterialType Type)
	{
		switch (Type)
		{
		case ESurfaceMaterialType::Opaque: return LOCTEXT("OpaquePbr", "Opaque PBR");
		case ESurfaceMaterialType::Metal: return LOCTEXT("MetalPbr", "Metal (metallic map required)");
		case ESurfaceMaterialType::Decal: return LOCTEXT("LegacyDecal", "Decal (opacity and decal master required)");
		default:
			const UEnum* Types = StaticEnum<ESurfaceMaterialType>();
			return FText::Format(LOCTEXT("LegacyKindFmt", "{0} (custom setup required)"),
				Types->GetDisplayNameTextByValue(static_cast<int64>(Type)));
		}
	}

	static bool HasBaseColor(const FSurfaceCandidate& Candidate)
	{
		return Candidate.Maps.ContainsByPredicate([](const FSurfaceMapArtifact& Map)
		{
			return Map.Type == ESurfaceMapType::BaseColor
				&& (!Map.SourceUrl.IsEmpty() || !Map.AbsoluteLocalPath.IsEmpty());
		});
	}

	/** Decode PNG/JPEG bytes into a transient texture the panel can draw. */
	static UTexture2D* DecodeToTexture(const TArray<uint8>& Bytes)
	{
		IImageWrapperModule& Module = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		const EImageFormat Format = Module.DetectImageFormat(Bytes.GetData(), Bytes.Num());
		if (Format == EImageFormat::Invalid) { return nullptr; }

		TSharedPtr<IImageWrapper> Wrapper = Module.CreateImageWrapper(Format);
		if (!Wrapper.IsValid() || !Wrapper->SetCompressed(Bytes.GetData(), Bytes.Num())) { return nullptr; }

		TArray64<uint8> Raw;
		if (!Wrapper->GetRaw(ERGBFormat::BGRA, 8, Raw)) { return nullptr; }

		UTexture2D* Texture = UTexture2D::CreateTransient(Wrapper->GetWidth(), Wrapper->GetHeight(), PF_B8G8R8A8);
		if (!Texture) { return nullptr; }
		Texture->SRGB = true;

		void* Mip = Texture->GetPlatformData()->Mips[0].BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Mip, Raw.GetData(), Raw.Num());
		Texture->GetPlatformData()->Mips[0].BulkData.Unlock();
		Texture->UpdateResource();
		return Texture;
	}
}

void SSurfaceForgePanel::Construct(const FArguments&)
{
	RefreshDefinitionList();
	if (USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get())
	{
		for (const FName Id : Subsystem->GetProviderIds())
		{
			ProviderOptions.Add(MakeShared<FString>(Id.ToString()));
		}
	}

	// The main generator offers finishes its default workflow can actually produce. An existing
	// custom definition stays unchanged and readable; its specialist setup still lives in Details.
	MaterialTypeOptions.Add(MakeShared<ESurfaceMaterialType>(ESurfaceMaterialType::Opaque));
	MaterialTypeOptions.Add(MakeShared<ESurfaceMaterialType>(ESurfaceMaterialType::Metal));

	ChildSlot
	[
		SNew(SBorder).BorderImage(FAppStyle::GetBrush("Brushes.Panel")).Padding(12)
		[
			SNew(SVerticalBox)

			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 4)
			[
				SNew(STextBlock)
					.Text(LOCTEXT("Title", "SurfaceForge"))
					.Font(FAppStyle::GetFontStyle("HeadingExtraSmall"))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 10)
			[
				SNew(STextBlock).AutoWrapText(true)
					.Text(this, &SSurfaceForgePanel::ProviderStatusText)
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
			]

			// The work on the left, the controls on the right, at the same 0.62/0.38 the Mesh
			// Definition editor uses - and for the same reason: the thing being judged is what reading
			// order should reach first, and it is the half that wants the width.
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SNew(SSplitter).Orientation(Orient_Horizontal)

				+ SSplitter::Slot().Value(0.62f)
				[
					SNew(SScrollBox)

					// Previews: the things still being chosen between.
					+ SScrollBox::Slot().Padding(0, 0, 8, 8)
					[
						SNew(SBox).Visibility_Lambda([this]
						{
							const USurfaceDefinition* D = Active();
							return D && D->LastImport.bSuccess && !D->Candidates.ContainsByPredicate(
								[](const FSurfaceCandidate& C) { return !C.bFullMaterial; }) ? EVisibility::Collapsed : EVisibility::Visible;
						})
						[
						SurfacePanel::Group(LOCTEXT("Candidates", "Base-colour swatches (2D)"),
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)[ BuildFocus() ]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SAssignNew(CandidateTiles, SWrapBox).UseAllottedSize(true)
							])
						]
					]

					// The material: what the chosen one became. A different kind of thing, so a
					// different place - mixing a finished material in among the candidates is what
					// made this confusing.
					+ SScrollBox::Slot().Padding(0, 0, 8, 0)
					[
						SurfacePanel::Group(LOCTEXT("Material", "Last import: material and maps"),
							SAssignNew(MaterialBox, SVerticalBox))
					]
				]

				+ SSplitter::Slot().Value(0.38f)
				[
					SNew(SScrollBox)
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildDefinitionRow() ]
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildBrief() ]
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildActions() ]
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildControls() ]
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildFinish() ]
				]
			]

			+ SVerticalBox::Slot().AutoHeight().Padding(0, 8, 0, 0)
			[
				SNew(STextBlock).AutoWrapText(true).Text(this, &SSurfaceForgePanel::StatusText)
			]
		]
	];

	Live = SharedThis(this);
	RegisterActiveTimer(0.5f, FWidgetActiveTimerDelegate::CreateSP(this, &SSurfaceForgePanel::Tick));
}

SSurfaceForgePanel::~SSurfaceForgePanel() = default;

void SSurfaceForgePanel::RefreshDefinitionList()
{
	DefinitionOptions.Reset();
	FAssetRegistryModule& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	TArray<FAssetData> Assets;
	Registry.Get().GetAssetsByClass(USurfaceDefinition::StaticClass()->GetClassPathName(), Assets, true);
	for (const FAssetData& Asset : Assets)
	{
		DefinitionOptions.Add(MakeShared<FString>(Asset.GetObjectPathString()));
	}
	DefinitionOptions.Sort([](const TSharedPtr<FString>& A, const TSharedPtr<FString>& B) { return *A < *B; });

	if (!Active() && DefinitionOptions.Num() > 0)
	{
		SetActiveDefinition(Cast<USurfaceDefinition>(FSoftObjectPath(*DefinitionOptions[0]).TryLoad()));
	}
}

void SSurfaceForgePanel::SetActiveDefinition(USurfaceDefinition* Definition)
{
	ActiveDefinition = Definition;
	Message.Reset();
	Previews.Reset();
	PreviewsRequested.Reset();
	MapBrushes.Reset();
	FocusedCandidateId.Reset();
	LastCandidateSignature = MAX_uint32;
	LastMaterialSignature = MAX_uint32;
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildDefinitionRow()
{
	return SurfacePanel::Group(LOCTEXT("Definition", "Surface"),
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			SNew(SComboBox<TSharedPtr<FString>>)
			.OptionsSource(&DefinitionOptions)
			.OnGenerateWidget_Lambda([](TSharedPtr<FString> In)
			{
				return SNew(STextBlock).Text(FText::FromString(FPackageName::GetShortName(*In)));
			})
			.OnSelectionChanged_Lambda([this](TSharedPtr<FString> In, ESelectInfo::Type)
			{
				if (In.IsValid()) { SetActiveDefinition(Cast<USurfaceDefinition>(FSoftObjectPath(*In).TryLoad())); }
			})
			[
				SNew(STextBlock).Text_Lambda([this]
				{
					return Active() ? FText::FromString(Active()->GetName())
						: LOCTEXT("NoDefinition", "no surface chosen");
				})
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(8, 0, 0, 0)
		[
			SNew(SButton).Text(LOCTEXT("New", "New Surface"))
				.ToolTipText(LOCTEXT("NewTip", "Create a Surface Definition asset to work in."))
				.OnClicked(this, &SSurfaceForgePanel::OnNewDefinition)
		]);
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildBrief()
{
	return SurfacePanel::Group(LOCTEXT("Brief", "What to make"),
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SBox).HeightOverride(56)
			[
				SNew(SMultiLineEditableTextBox)
				.HintText(LOCTEXT("PromptHint",
					"Describe the material, not a picture of it - \"weathered rusted steel deck plate\""))
				.Text_Lambda([this] { return Active() ? FText::FromString(Active()->Prompt) : FText::GetEmpty(); })
				.OnTextCommitted_Lambda([this](const FText& In, ETextCommit::Type)
				{
					if (USurfaceDefinition* D = Active()) { D->Prompt = In.ToString(); D->MarkPackageDirty(); }
				})
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().VAlign(VAlign_Center).FillWidth(1.f)
			[
				SNew(STextBlock).AutoWrapText(true).Text_Lambda([this]
				{
					const USurfaceDefinition* D = Active();
					if (!D || D->ReferenceImage.IsNull())
					{
						return LOCTEXT("NoRef", "Optional reference");
					}
					return FText::Format(LOCTEXT("RefIs", "Reference photo: {0}"),
						FText::FromString(D->ReferenceImage.ToSoftObjectPath().GetAssetName()));
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
			[
				SNew(SButton).Text(LOCTEXT("UseSelected", "Use selected texture"))
					.ToolTipText(LOCTEXT("UseSelectedTip",
						"Take the texture selected in the Content Browser as the reference. On the local model a "
						"reference replaces the prompt rather than steering it; PATINA uses both."))
					.OnClicked(this, &SSurfaceForgePanel::OnUseSelectedTexture)
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
			[
				SNew(SButton).Text(LOCTEXT("ClearRef", "Clear"))
					.OnClicked(this, &SSurfaceForgePanel::OnClearReference)
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
		[
			SNew(SButton).Text(LOCTEXT("PhotoRelief", "From photo..."))
				.ToolTipText(LOCTEXT("PhotoReliefTip", "Keep a local PNG or JPEG as base color. Estimate relief from brightness and use the selected Opaque or Metal finish. Runs locally."))
				.IsEnabled_Lambda([this] { return Active() && !Active()->IsBusy(); })
				.OnClicked(this, &SSurfaceForgePanel::OnImportLocal, false)
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
		[
			SNew(SButton).Text(LOCTEXT("ImportMaps", "From maps..."))
				.ToolTipText(LOCTEXT("ImportMapsTip", "Choose the base-color PNG beside normal.png and roughness.png. Include metallic.png for metal and any additional named maps."))
				.IsEnabled_Lambda([this] { return Active() && !Active()->IsBusy(); })
				.OnClicked(this, &SSurfaceForgePanel::OnImportLocal, true)
		]
		]);
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildControls()
{
	return SurfacePanel::AdvancedGroup(LOCTEXT("How", "Generation settings"),
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
		[ SNew(STextBlock).Text(LOCTEXT("Provider", "Provider")) ]
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			SNew(SComboBox<TSharedPtr<FString>>)
			.OptionsSource(&ProviderOptions)
			.OnGenerateWidget_Lambda([](TSharedPtr<FString> In) { return SNew(STextBlock).Text(FText::FromString(*In)); })
			.OnSelectionChanged_Lambda([this](TSharedPtr<FString> In, ESelectInfo::Type)
			{
				if (In.IsValid() && Active())
				{
					Active()->ProviderId = FName(**In);
					Active()->ModelId.Reset();
					Active()->MarkPackageDirty();
				}
			})
			[
				SNew(STextBlock).Text_Lambda([this]
				{
					return Active() ? FText::FromName(Active()->ProviderId) : FText::GetEmpty();
				})
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0, 6, 0)
		[ SNew(STextBlock).Text(LOCTEXT("Variants", "Variants")) ]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(60)
			[
				SNew(SSpinBox<int32>).MinValue(1).MaxValue(8)
				.Value_Lambda([this] { return Active() ? Active()->Control.Variants : 4; })
				.OnValueChanged_Lambda([this](int32 V)
				{
					if (Active()) { Active()->Control.Variants = V; Active()->MarkPackageDirty(); }
				})
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0, 6, 0)
		[ SNew(STextBlock).Text(LOCTEXT("Res", "Resolution")) ]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(84)
			[
				SNew(SSpinBox<int32>).MinValue(256).Delta(256)
				.ToolTipText(LOCTEXT("ResTip",
					"Requested generation resolution, subject to the selected model's supported sizes. "
					"This is not necessarily the size of the final texture."))
				.MaxValue_Lambda([this] { return ProviderMaxResolution(); })
				.MaxSliderValue_Lambda([this] { return ProviderMaxResolution(); })
				.Value_Lambda([this] { return Active() ? Active()->Control.Resolution : 512; })
				.OnValueChanged_Lambda([this](int32 V)
				{
					if (Active())
					{
						Active()->Control.Resolution = FMath::Min(V, ProviderMaxResolution());
						Active()->MarkPackageDirty();
					}
				})
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12, 0, 0, 0)
		[
			SNew(SCheckBox)
			.IsChecked_Lambda([this]
			{
				return Active() && Active()->Control.bTileable ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
			})
			.OnCheckStateChanged_Lambda([this](ECheckBoxState S)
			{
				if (Active()) { Active()->Control.bTileable = (S == ECheckBoxState::Checked); Active()->MarkPackageDirty(); }
			})
			[ SNew(STextBlock).Text(LOCTEXT("Tileable", "Tileable")).Margin(FMargin(4, 0, 0, 0)) ]
		]);
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildFinish()
{
	return SurfacePanel::AdvancedGroup(LOCTEXT("Finish", "Material import settings"),
		SNew(SVerticalBox)
		.IsEnabled_Lambda([this] { return Active() && !Active()->IsBusy(); })
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
			[ SNew(STextBlock).Text(LOCTEXT("Kind", "Kind")) ]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(SComboBox<TSharedPtr<ESurfaceMaterialType>>)
				.OptionsSource(&MaterialTypeOptions)
				.ToolTipText(LOCTEXT("KindTip",
					"Opaque uses a standard surface master. Metal requires a metallic map. Decals require "
					"opacity and a decal master; other specialist finishes need a reviewed custom master."))
				.OnGenerateWidget_Lambda([](TSharedPtr<ESurfaceMaterialType> In)
				{
					return SNew(STextBlock).Text(In.IsValid() ? SurfacePanel::FinishLabel(*In) : FText::GetEmpty());
				})
				.OnSelectionChanged_Lambda([this](TSharedPtr<ESurfaceMaterialType> In, ESelectInfo::Type)
				{
					if (In.IsValid() && Active() && !Active()->IsBusy())
					{
						Active()->Modify();
						Active()->Finish.MaterialType = *In;
						Active()->MarkPackageDirty();
					}
				})
				[
					SNew(STextBlock).Text_Lambda([this]
					{
						const USurfaceDefinition* D = Active();
						return D ? SurfacePanel::FinishLabel(D->Finish.MaterialType) : FText::GetEmpty();
					})
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
			[ SNew(STextBlock).Text(LOCTEXT("Upscale", "Final upscale for new swatches")) ]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(SSpinBox<int32>).MinValue(0).MaxValue(4).Delta(2)
				.ToolTipText(LOCTEXT("UpscaleTip",
					"Set this before generating swatches. A selected swatch keeps its original upscale choice. "
					"0 keeps the generated size; 2 and 4 upscale the final material only when the model supports it."))
				.Value_Lambda([this]
				{
					const USurfaceDefinition* D = Active();
					if (!D) { return 0; }
					const FString* Found = D->Control.Extra.Find(TEXT("upscale"));
					return Found ? FCString::Atoi(**Found) : 0;
				})
				.OnValueChanged_Lambda([this](int32 V)
				{
					if (USurfaceDefinition* D = Active())
					{
						const int32 Snapped = V >= 3 ? 4 : (V >= 1 ? 2 : 0);
						D->Control.Extra.Add(TEXT("upscale"), FString::FromInt(Snapped));
						D->MarkPackageDirty();
					}
				})
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
			[ SNew(STextBlock).Text(LOCTEXT("Width", "Tile width hint (cm)")) ]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(SSpinBox<float>).MinValue(1.f).MaxValue(2000.f).Delta(1.f)
				.ToolTipText(LOCTEXT("WidthTip",
					"Used on the next import only if the parent material reads PhysicalWidthCm for mapping. "
					"It does not rescale your mesh or change UVs by itself."))
				.Value_Lambda([this] { return Active() ? Active()->Finish.PhysicalWidthCm : 100.f; })
				.OnValueChanged_Lambda([this](float V)
				{
					if (Active()) { Active()->Finish.PhysicalWidthCm = V; Active()->MarkPackageDirty(); }
				})
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SCheckBox)
			.ToolTipText(LOCTEXT("FlipNormalGTip", "Flip the imported normal map's green channel on the next import. Use only if the supplied normal convention renders bumps inverted. This does not affect the 2D swatch."))
			.IsChecked_Lambda([this]
			{
				return Active() && Active()->Finish.bFlipNormalGreen ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
			})
			.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
			{
				if (USurfaceDefinition* D = Active(); D && !D->IsBusy())
				{
					D->Modify();
					D->Finish.bFlipNormalGreen = (State == ECheckBoxState::Checked);
					D->MarkPackageDirty();
				}
			})
			[ SNew(STextBlock).Text(LOCTEXT("FlipNormalG", "Flip normal green on import")) ]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[ BuildPlacement() ]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SCheckBox)
			.IsChecked_Lambda([this] { return Active() && Active()->Finish.bSaveAssets ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
			{
				if (USurfaceDefinition* D = Active(); D && !D->IsBusy())
				{
					D->Modify(); D->Finish.bSaveAssets = State == ECheckBoxState::Checked; D->MarkPackageDirty();
				}
			})
			[ SNew(STextBlock).Text(LOCTEXT("SaveImportedAssets", "Save new material and textures to disk")) ]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock).AutoWrapText(true)
				.Text(LOCTEXT("PackedUVHint", "Packed UV combines occlusion, roughness and metallic in one linear texture for opaque surfaces."))
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
		]);
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildPlacement()
{
	using EMode = ESurfacePlacement;
	auto Scalar = [this](const FText& Label, float FSurfaceFinishSettings::*Field, float DefaultValue, TOptional<float> MinValue)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)[ SNew(STextBlock).Text(Label) ]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(SSpinBox<float>).MinValue(MinValue).MinSliderValue(MinValue).MaxSliderValue(10.f).Delta(.01f)
				.Value_Lambda([this, Field, DefaultValue] { return Active() ? Active()->Finish.*Field : DefaultValue; })
				.OnValueCommitted_Lambda([this, Field](float V, ETextCommit::Type)
				{
					if (USurfaceDefinition* D = Active(); D && !D->IsBusy())
					{
						D->Modify(); D->Finish.*Field = V; D->MarkPackageDirty();
					}
				})
			];
	};
	return SNew(SExpandableArea)
		.InitiallyCollapsed(true)
		.AreaTitle(LOCTEXT("PlacementAdvanced", "Placement"))
		.BodyContent()
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 4)
			[
				SNew(SSegmentedControl<EMode>)
				.Value_Lambda([this] { return Active() ? Active()->Finish.Placement : EMode::Automatic; })
				.OnValueChanged_Lambda([this](EMode Mode)
				{
					if (USurfaceDefinition* D = Active(); D && !D->IsBusy())
					{
						D->Modify(); D->Finish.Placement = Mode; D->MarkPackageDirty();
					}
				})
				+ SSegmentedControl<EMode>::Slot(EMode::Automatic).Text(LOCTEXT("AutoMaster", "Automatic"))
				+ SSegmentedControl<EMode>::Slot(EMode::MeshUV).Text(LOCTEXT("UVMaster", "Mesh UV"))
				+ SSegmentedControl<EMode>::Slot(EMode::CompactUV).Text(LOCTEXT("CompactUV", "Packed UV"))
				+ SSegmentedControl<EMode>::Slot(EMode::World).Text(LOCTEXT("WorldMaster", "World"))
			]
			+ SVerticalBox::Slot().AutoHeight()[ Scalar(LOCTEXT("Repeats", "Tiling multiplier"), &FSurfaceFinishSettings::UVTiling, 1.f, .001f) ]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SVerticalBox)
				.Visibility_Lambda([this] { return Active() && Active()->Finish.Placement != EMode::World ? EVisibility::Visible : EVisibility::Collapsed; })
				+ SVerticalBox::Slot().AutoHeight()[ Scalar(LOCTEXT("OffsetU", "U offset (tiles)"), &FSurfaceFinishSettings::UVOffsetU, 0.f, {}) ]
				+ SVerticalBox::Slot().AutoHeight()[ Scalar(LOCTEXT("OffsetV", "V offset (tiles)"), &FSurfaceFinishSettings::UVOffsetV, 0.f, {}) ]
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SVerticalBox)
				.Visibility_Lambda([this] { return Active() && Active()->Finish.Placement == EMode::World ? EVisibility::Visible : EVisibility::Collapsed; })
				+ SVerticalBox::Slot().AutoHeight()[ Scalar(LOCTEXT("WorldX", "X offset (cm)"), &FSurfaceFinishSettings::WorldOffsetX, 0.f, {}) ]
				+ SVerticalBox::Slot().AutoHeight()[ Scalar(LOCTEXT("WorldY", "Y offset (cm)"), &FSurfaceFinishSettings::WorldOffsetY, 0.f, {}) ]
				+ SVerticalBox::Slot().AutoHeight()[ Scalar(LOCTEXT("WorldZ", "Z offset (cm)"), &FSurfaceFinishSettings::WorldOffsetZ, 0.f, {}) ]
			]
		];
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildActions()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
		[
			SNew(STextBlock).AutoWrapText(true).Text(this, &SSurfaceForgePanel::EstimateText)
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 4.f))
			+ SWrapBox::Slot()
			[
				SNew(SButton).Text(LOCTEXT("Generate", "Generate swatches"))
					.ToolTipText(LOCTEXT("GenerateTip",
						"Request base-colour swatches to compare looks. These are flat images, not lit material previews."))
					.IsEnabled(this, &SSurfaceForgePanel::CanGenerate)
					.OnClicked(this, &SSurfaceForgePanel::OnGenerate)
			]
			+ SWrapBox::Slot()
			[
				SNew(SButton).Text(LOCTEXT("KeepSwatch", "Use exact swatch"))
					.ToolTipText(LOCTEXT("KeepSwatchTip", "Keep the chosen base color exactly. Estimate relief locally from its brightness, with uniform roughness and metalness."))
					.Visibility_Lambda([this] { return CanGraduate() ? EVisibility::Visible : EVisibility::Collapsed; })
					.IsEnabled_Lambda([this] { return CanGraduate() && Previews.Contains(Active()->SelectedCandidateId); })
					.OnClicked(this, &SSurfaceForgePanel::OnMakeMapsFromSwatch)
			]
			+ SWrapBox::Slot()
			[
				SNew(SButton).Text(LOCTEXT("Graduate", "Generate full maps"))
					.ToolTipText(LOCTEXT("GraduateTip",
						"Request maps using the selected swatch's inputs. The result may differ from the swatch. If a material instance is created, inspect it in Unreal's material editor."))
					.Visibility_Lambda([this] { return CanGraduate() ? EVisibility::Visible : EVisibility::Collapsed; })
					.OnClicked(this, &SSurfaceForgePanel::OnGraduate)
			]
			+ SWrapBox::Slot()
			[
				SNew(SButton).Text(LOCTEXT("ReimportSelected", "Reimport selected take"))
					.Visibility_Lambda([this]
					{
						const FSurfaceCandidate* Selected = Active() ? Active()->FindSelectedCandidatePtr() : nullptr;
						return Selected && Selected->bFullMaterial ? EVisibility::Visible : EVisibility::Collapsed;
					})
					.IsEnabled_Lambda([this] { return Active() && !Active()->IsBusy(); })
					.ToolTipText(LOCTEXT("ReimportSelectedTip", "Import this take with the current finish into new assets. A complete local cache works offline."))
					.OnClicked_Lambda([this]
					{
						if (USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get(); Subsystem && Active())
							Subsystem->DownloadAndImport(Active(), Active()->SelectedCandidateId, {});
						return FReply::Handled();
					})
			]
		];
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildFocus()
{
	// One large preview, because a 128px swatch is enough to tell four rusts apart and not enough to
	// judge one. Clicking any tile puts it here.
	return SNew(SHorizontalBox)
		.Visibility_Lambda([this] { return Previews.Contains(FocusedCandidateId) ? EVisibility::Visible : EVisibility::Collapsed; })
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SBox).WidthOverride(320).HeightOverride(320)
			[
				SNew(SBorder).BorderImage(FAppStyle::GetBrush("Brushes.Recessed")).Padding(2)
				[
					SNew(SImage).Image_Lambda([this]() -> const FSlateBrush*
					{
						if (const TSharedPtr<FPreview>* Found = Previews.Find(FocusedCandidateId))
						{
							return (*Found)->Brush.Get();
						}
						return FAppStyle::GetBrush("Checkerboard");
					})
				]
			]
		]
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Top).Padding(12, 0, 0, 0)
		[
			SNew(STextBlock).AutoWrapText(true).Text_Lambda([this]
			{
				const USurfaceDefinition* D = Active();
				if (!D) { return FText::GetEmpty(); }
				const FSurfaceCandidate* C = D->Candidates.FindByPredicate(
					[this](const FSurfaceCandidate& X) { return X.CandidateId == FocusedCandidateId; });
				if (!C)
				{
					return LOCTEXT("PickToLook", "Click a base-colour swatch to see it larger. Use the material editor to judge lighting, normals and roughness.");
				}
				return FText::Format(LOCTEXT("FocusFmt", "Flat base-colour swatch | seed {0} | {1}\n{2}"),
					FText::AsNumber(C->Seed),
					FText::FromString(C->ModelId),
					FText::FromString(C->ResolvedPrompt.IsEmpty() ? C->PromptSnapshot : C->ResolvedPrompt));
			})
		];
}

void SSurfaceForgePanel::EnsurePreview(const FSurfaceCandidate& Candidate)
{
	if (Previews.Contains(Candidate.CandidateId) || PreviewsRequested.Contains(Candidate.CandidateId)) { return; }

	const FSurfaceMapArtifact* Base = Candidate.Maps.FindByPredicate(
		[](const FSurfaceMapArtifact& M) { return M.Type == ESurfaceMapType::BaseColor; });
	if (!Base) { return; }

	PreviewsRequested.Add(Candidate.CandidateId);
	const FString Id = Candidate.CandidateId;
	const TWeakObjectPtr<USurfaceDefinition> DefinitionAtRequest = ActiveDefinition;
	TWeakPtr<SSurfaceForgePanel> Weak = SharedThis(this);

	auto Accept = [Weak, Id, DefinitionAtRequest](const TArray<uint8>& Bytes)
	{
		TSharedPtr<SSurfaceForgePanel> Panel = Weak.Pin();
		if (!Panel.IsValid() || !DefinitionAtRequest.IsValid() || Panel->Active() != DefinitionAtRequest.Get()) { return; }
		if (UTexture2D* Texture = SurfacePanel::DecodeToTexture(Bytes))
		{
			TSharedPtr<FPreview> Preview = MakeShared<FPreview>();
			Preview->Texture.Reset(Texture);
			Preview->Brush = MakeShared<FSlateBrush>();
			Preview->Brush->SetResourceObject(Texture);
			Preview->Brush->ImageSize = FVector2D(128, 128);
			Panel->Previews.Add(Id, Preview);
			Panel->LastCandidateSignature = MAX_uint32;
		}
	};

	if (USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get())
	{
		Subsystem->FreezeSwatch(Active(), Id, [Accept, Weak, DefinitionAtRequest](const FString& Path, const FString& Error)
		{
			TArray<uint8> Bytes;
			if (!Path.IsEmpty() && FFileHelper::LoadFileToArray(Bytes, *Path)) Accept(Bytes);
			else if (TSharedPtr<SSurfaceForgePanel> Panel = Weak.Pin(); Panel && Panel->Active() == DefinitionAtRequest.Get()) Panel->Message = Error;
		});
	}
}

void SSurfaceForgePanel::RebuildCandidates()
{
	if (!CandidateTiles.IsValid()) { return; }
	CandidateTiles->ClearChildren();

	const USurfaceDefinition* D = Active();
	if (!D || !D->Candidates.ContainsByPredicate([](const FSurfaceCandidate& C) { return !C.bFullMaterial; }))
	{
		CandidateTiles->AddSlot().Padding(4)
		[
			SNew(STextBlock).AutoWrapText(true)
				.Text(LOCTEXT("NoCandidates",
					"No base-colour swatches yet. Describe a surface or select a reference image, then generate swatches."))
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
		];
		return;
	}

	for (const FSurfaceCandidate& Candidate : D->Candidates)
	{
		// Only the things still being chosen between. A graduated take is a material, and materials
		// live in their own section rather than as a tile that looks like another option.
		if (Candidate.bFullMaterial) { continue; }

		const bool bChosen = D->SelectedCandidateId == Candidate.CandidateId;
		const FString Id = Candidate.CandidateId;
		TSharedPtr<FPreview>* Found = Previews.Find(Id);

		TSharedRef<SWidget> Face = (Found && Found->IsValid())
			? StaticCastSharedRef<SWidget>(SNew(SImage).Image((*Found)->Brush.Get()))
			: StaticCastSharedRef<SWidget>(SNew(STextBlock)
				.Text(Candidate.Status == ESurfaceJobStatus::Succeeded && SurfacePanel::HasBaseColor(Candidate)
					? LOCTEXT("MissingPreviewImage", "Image not shown")
					: SurfacePanel::StatusLabel(Candidate.Status))
				.AutoWrapText(true)
				.Justification(ETextJustify::Center));

		CandidateTiles->AddSlot().Padding(6)
		[
			SNew(SBox).WidthOverride(150)
			[
				SNew(SBorder)
				.BorderImage(FAppStyle::GetBrush(bChosen ? "Brushes.Select" : "Brushes.Recessed"))
				.Padding(6)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SButton)
						.ButtonStyle(FAppStyle::Get(), "NoBorder")
						.ToolTipText(LOCTEXT("EnlargeTip", "Show a larger 2D base-colour swatch."))
						.OnClicked(this, &SSurfaceForgePanel::OnFocusCandidate, Id)
						[
							SNew(SBox).HeightOverride(128).WidthOverride(128)[ Face ]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
					[
						SNew(STextBlock)
							.Text(FText::Format(LOCTEXT("SeedFmt", "seed {0}"), FText::AsNumber(Candidate.Seed)))
							.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
					[
						SNew(SButton)
							.Text(bChosen ? LOCTEXT("Chosen", "chosen") : LOCTEXT("Choose", "Choose"))
							.IsEnabled(!bChosen && Candidate.Status == ESurfaceJobStatus::Succeeded && SurfacePanel::HasBaseColor(Candidate))
							.OnClicked(this, &SSurfaceForgePanel::OnSelectCandidate, Id)
					]
				]
			]
		];
	}
}

void SSurfaceForgePanel::RebuildMaterial()
{
	if (!MaterialBox.IsValid()) { return; }
	MaterialBox->ClearChildren();
	MaterialThumbnail.Reset();

	const USurfaceDefinition* D = Active();
	const bool bHave = D && (!D->LastImport.Maps.IsEmpty() || !D->LastImport.Material.IsNull()
		|| !D->LastImport.Error.IsEmpty() || !D->LastImport.Warnings.IsEmpty());
	if (!bHave)
	{
		MaterialBox->AddSlot().AutoHeight()
		[
			SNew(STextBlock).AutoWrapText(true)
				.Text(LOCTEXT("NoMaterial", "No completed import yet. Choose a base-colour swatch and build the material."))
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
		];
		return;
	}

	MaterialBox->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			SNew(STextBlock).AutoWrapText(true).Text(
				!D->LastImport.bSuccess
					? LOCTEXT("IncompleteImport", "Import incomplete. Any assets listed below are partial results.")
					: D->LastImport.Material.IsNull()
						? LOCTEXT("TexturesOnly", "Textures imported; no material instance.")
						: FText::Format(LOCTEXT("InstanceReady", "Material instance: {0}"),
							FText::FromString(D->LastImport.Material.ToSoftObjectPath().GetAssetName())))
		]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton).Text(LOCTEXT("OpenMaterial2", "Open material editor"))
				.IsEnabled(D->LastImport.bSuccess && !D->LastImport.Material.IsNull())
				.OnClicked(this, &SSurfaceForgePanel::OnOpenMaterial)
		]
	];

	const TSharedRef<SWrapBox> Maps = SNew(SWrapBox).UseAllottedSize(true);
	if (D->LastImport.bSuccess)
	{
		if (UMaterialInterface* Material = D->LastImport.Material.LoadSynchronous())
		{
			MaterialThumbnail = MakeShared<FAssetThumbnail>(Material, 256, 256, UThumbnailManager::Get().GetSharedThumbnailPool());
			MaterialBox->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0, 2, 0, 8)
			[
				SNew(SBox).WidthOverride(232).HeightOverride(232)[ MaterialThumbnail->MakeThumbnailWidget() ]
			];
		}
	}
	for (const FSurfaceImportedMap& Map : D->LastImport.Maps)
	{
		UTexture2D* Texture = Map.Texture.LoadSynchronous();
		if (!Texture) { continue; }

		const FString Key = Texture->GetPathName();
		TSharedPtr<FSlateBrush>& Brush = MapBrushes.FindOrAdd(Key);
		if (!Brush.IsValid())
		{
			Brush = MakeShared<FSlateBrush>();
			Brush->SetResourceObject(Texture);
			Brush->ImageSize = FVector2D(96, 96);
		}

		const UEnum* Enum = StaticEnum<ESurfaceMapType>();
		Maps->AddSlot().Padding(6)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SButton)
				.ButtonStyle(FAppStyle::Get(), "NoBorder")
				.ToolTipText(LOCTEXT("OpenTexTip", "Open this texture."))
				.OnClicked(this, &SSurfaceForgePanel::OnOpenTexture, TWeakObjectPtr<UTexture2D>(Texture))
				[
					SNew(SBox).WidthOverride(96).HeightOverride(96)
					[ SNew(SImage).Image(Brush.Get()) ]
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 3, 0, 0)
			[
				SNew(STextBlock)
					.Text(Enum->GetDisplayNameTextByValue(static_cast<int64>(Map.Type)))
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
			]
		];
	}
	MaterialBox->AddSlot().AutoHeight()[ Maps ];
	if (!D->LastImport.Maps.IsEmpty())
	{
		MaterialBox->AddSlot().AutoHeight()
		[
			SNew(STextBlock).AutoWrapText(true)
				.Text(LOCTEXT("MapThumbnails", "Flat map thumbnails. Open the material editor for lit preview. Check Content Browser for unsaved assets."))
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
		];
	}
	if (!D->LastImport.Error.IsEmpty())
	{
		MaterialBox->AddSlot().AutoHeight()
		[
			SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(D->LastImport.Error))
		];
	}

	for (const FString& Warning : D->LastImport.Warnings)
	{
		MaterialBox->AddSlot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(STextBlock).AutoWrapText(true).Text(FText::FromString(Warning))
				.ColorAndOpacity(FSlateColor(FLinearColor(0.95f, 0.75f, 0.3f)))
		];
	}
}

FReply SSurfaceForgePanel::OnFocusCandidate(FString CandidateId)
{
	FocusedCandidateId = CandidateId;
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnOpenTexture(TWeakObjectPtr<UTexture2D> Texture)
{
	if (UTexture2D* Asset = Texture.Get())
	{
		GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Asset);
	}
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnSelectCandidate(FString CandidateId)
{
	FString Error;
	if (USurfaceForgeSubsystem* S = USurfaceForgeSubsystem::Get())
	{
		S->SelectCandidate(Active(), CandidateId, Error);
	}
	Message = Error;
	FocusedCandidateId = CandidateId;
	LastCandidateSignature = MAX_uint32;
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnNewDefinition()
{
	USurfaceForgeSubsystem* S = USurfaceForgeSubsystem::Get();
	if (!S) { return FReply::Handled(); }

	FSurfaceDefinitionSpec Spec;
	Spec.Control = USurfaceForgeSettings::Get()->DefaultControl;
	Spec.Finish = USurfaceForgeSettings::Get()->DefaultFinish;
	Spec.ProviderId = USurfaceForgeSettings::Get()->DefaultProviderId;

	FString Error;
	if (USurfaceDefinition* Made = S->CreateDefinition(TEXT("SFD_NewSurface"), Spec, Error))
	{
		RefreshDefinitionList();
		SetActiveDefinition(Made);
		Message = FString::Printf(TEXT("Created %s."), *Made->GetName());
	}
	else { Message = Error; }
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnUseSelectedTexture()
{
	FContentBrowserModule& Browser = FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
	TArray<FAssetData> Selected;
	Browser.Get().GetSelectedAssets(Selected);

	for (const FAssetData& Asset : Selected)
	{
		if (UTexture2D* Texture = Cast<UTexture2D>(Asset.GetAsset()))
		{
			if (USurfaceDefinition* D = Active())
			{
				D->ReferenceImage = Texture;
				D->MarkPackageDirty();
				Message = FString::Printf(TEXT("Reference set to %s."), *Texture->GetName());
			}
			return FReply::Handled();
		}
	}
	Message = TEXT("Select a Texture2D in the Content Browser first.");
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnClearReference()
{
	if (USurfaceDefinition* D = Active()) { D->ReferenceImage = nullptr; D->MarkPackageDirty(); }
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnImportLocal(bool bUseExistingMaps)
{
	IDesktopPlatform* Desktop = FDesktopPlatformModule::Get();
	USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get();
	if (!Desktop || !Subsystem || !Active()) return FReply::Handled();
	TArray<FString> Paths;
	const void* Parent = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(AsShared());
	if (Desktop->OpenFileDialog(Parent, bUseExistingMaps ? TEXT("Choose base color from the map set") : TEXT("Choose a surface photo"),
		FPaths::ProjectDir(), FString(), bUseExistingMaps ? TEXT("Base-color PNG|*.png") : TEXT("Surface images|*.png;*.jpg;*.jpeg"),
		EFileDialogFlags::None, Paths) && !Paths.IsEmpty())
	{
		const FSurfaceImportOutcome Result = Subsystem->ImportLocalSurface(Active(), Paths[0], bUseExistingMaps);
		Message = Result.bSuccess ? FString::Printf(TEXT("Created %s"), *Result.Material.GetAssetName()) : Result.Error;
	}
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnMakeMapsFromSwatch()
{
	if (USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get(); Subsystem && Active())
	{
		const FSurfaceImportOutcome Result = Subsystem->MakeMapsFromSwatch(Active(), Active()->SelectedCandidateId);
		Message = Result.bSuccess ? FString::Printf(TEXT("Created %s from the chosen swatch"), *Result.Material.GetAssetName()) : Result.Error;
	}
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnGenerate()
{
	FString Error;
	if (USurfaceForgeSubsystem* S = USurfaceForgeSubsystem::Get()) { S->GenerateCandidates(Active(), Error); }
	Message = Error;
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnGraduate()
{
	FString Error;
	if (USurfaceForgeSubsystem* S = USurfaceForgeSubsystem::Get()) { S->Graduate(Active(), Error); }
	Message = Error;
	return FReply::Handled();
}

FReply SSurfaceForgePanel::OnOpenMaterial()
{
	if (const USurfaceDefinition* D = Active())
	{
		if (D->LastImport.bSuccess)
		{
			if (UObject* Material = D->LastImport.Material.LoadSynchronous())
			{
				GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Material);
				return FReply::Handled();
			}
		}
		Message = TEXT("No completed material instance could be opened.");
	}
	return FReply::Handled();
}

int32 SSurfaceForgePanel::ProviderMaxResolution() const
{
	USurfaceForgeSubsystem* S = USurfaceForgeSubsystem::Get();
	const USurfaceDefinition* D = Active();
	if (S && D)
	{
		if (TSharedPtr<ISurfaceProvider> Provider = S->ResolveProvider(D))
		{
			const FString ModelId = D->ModelId.IsEmpty() ? Provider->GetDefaultModelId() : D->ModelId;
			const int32 Max = Provider->GetCapsForModel(ModelId).MaxResolution;
			if (Max > 0) { return Max; }
		}
	}
	return 2048;
}

bool SSurfaceForgePanel::CanGenerate() const
{
	const USurfaceDefinition* D = Active();
	return D && D->HasInput() && !D->IsBusy();
}

bool SSurfaceForgePanel::CanGraduate() const
{
	const USurfaceDefinition* D = Active();
	const FSurfaceCandidate* Chosen = D ? D->FindSelectedCandidatePtr() : nullptr;
	return D && !D->IsBusy() && Chosen && !Chosen->bFullMaterial
		&& Chosen->Status == ESurfaceJobStatus::Succeeded && SurfacePanel::HasBaseColor(*Chosen);
}

FText SSurfaceForgePanel::ProviderStatusText() const
{
	USurfaceForgeSubsystem* S = USurfaceForgeSubsystem::Get();
	if (!S) { return FText::GetEmpty(); }

	TArray<FString> Parts;
	for (const FName Id : S->GetProviderIds())
	{
		FSurfaceProviderCaps Caps;
		bool bAvailable = false;
		FString Reason;
		S->DescribeProvider(Id, Caps, bAvailable, Reason);
		Parts.Add(bAvailable
			? FString::Printf(TEXT("%s ready"), *Id.ToString())
			: FString::Printf(TEXT("%s unavailable - %s"), *Id.ToString(), *Reason));
	}
	return FText::FromString(FString::Join(Parts, TEXT("   |   ")));
}

FText SSurfaceForgePanel::EstimateText() const
{
	USurfaceForgeSubsystem* S = USurfaceForgeSubsystem::Get();
	const USurfaceDefinition* D = Active();
	if (!S || !D) { return FText::GetEmpty(); }
	const FSurfaceCandidate* Selected = D->FindSelectedCandidatePtr();
	if (Selected && Selected->bFullMaterial && Selected->ProviderId == FName(TEXT("LocalFiles")))
	{
		return LOCTEXT("LocalFileTake", "Local source files. Reimport creates a new material.");
	}

	const auto Estimate = [&](bool bFullMaterial) -> FText
	{
		if (bFullMaterial && !D->FindSelectedCandidatePtr())
		{
			return LOCTEXT("PickEstimate", "choose a swatch");
		}
		FSurfaceSubmitRequest Request;
		TSharedPtr<ISurfaceProvider> Provider;
		FString Reason;
		if (!S->BuildGenerationPlan(D, bFullMaterial, Request, Provider, Reason) || !Provider.IsValid())
		{
			return Reason.IsEmpty() ? LOCTEXT("NoEstimate", "unavailable") : FText::FromString(Reason);
		}
		const FString Price = Provider->DescribeCost(Request.Control, bFullMaterial);
		return FText::Format(LOCTEXT("EstimateProvider", "{0} | {1}"),
			FText::FromString(Provider->GetDisplayName()),
			Price.IsEmpty() ? LOCTEXT("NoQuote", "no price estimate") : FText::FromString(Price));
	};

	return FText::Format(LOCTEXT("EstimateFmt", "Swatches: {0}\nMaterial from selected swatch: {1}"),
		Estimate(false), Estimate(true));
}

FText SSurfaceForgePanel::StatusText() const
{
	const USurfaceDefinition* D = Active();
	if (!D) { return FText::FromString(Message); }

	if (!Message.IsEmpty()) { return FText::FromString(Message); }
	if (!D->LastError.IsEmpty()) { return FText::FromString(D->LastError); }

	switch (D->Status)
	{
	case ESurfaceDefinitionStatus::Submitting: return LOCTEXT("SubmittingWork", "Submitting generation request...");
	case ESurfaceDefinitionStatus::Generating: return LOCTEXT("GeneratingWork", "Generating swatches or material maps...");
	case ESurfaceDefinitionStatus::Downloading: return LOCTEXT("DownloadingMaps", "Downloading and importing maps...");
	case ESurfaceDefinitionStatus::Generated: return LOCTEXT("GeneratedOnly", "Generation finished. Assets are not imported by generation alone.");
	case ESurfaceDefinitionStatus::Imported:
		return !D->LastImport.bSuccess ? LOCTEXT("ImportNotReady", "Import incomplete. Review the last import.")
			: D->LastImport.Material.IsNull() ? LOCTEXT("StatusMapsOnly", "Textures imported; no material instance.")
				: LOCTEXT("StatusImported", "Material instance created. Open the material editor to review it.");
	case ESurfaceDefinitionStatus::Failed: return LOCTEXT("FailedWork", "The latest task failed. Review the last import for details.");
	default: return LOCTEXT("ReadyToStart", "Describe a surface or choose a reference image to begin.");
	}
}

EActiveTimerReturnType SSurfaceForgePanel::Tick(double, float)
{
	const USurfaceDefinition* D = Active();
	if (D)
	{
		for (const FSurfaceCandidate& Candidate : D->Candidates)
		{
			if (!Candidate.bFullMaterial && Candidate.Status == ESurfaceJobStatus::Succeeded) { EnsurePreview(Candidate); }
		}

		// A cheap "has anything changed" test, so the tiles rebuild when they need to and not twice a
		// second while nothing is happening.
		uint32 Signature = HashCombineFast(GetTypeHash(D->SelectedCandidateId), GetTypeHash(Previews.Num()));
		for (const FSurfaceCandidate& Candidate : D->Candidates)
		{
			Signature = HashCombineFast(Signature, GetTypeHash(Candidate.CandidateId));
			Signature = HashCombineFast(Signature, static_cast<uint32>(Candidate.Status));
			Signature = HashCombineFast(Signature, static_cast<uint32>(SurfacePanel::HasBaseColor(Candidate)));
		}
		if (Signature != LastCandidateSignature)
		{
			LastCandidateSignature = Signature;

			// Focus follows the chosen one, then the newest thing worth looking at, so the large
			// preview is never blank while there is something to show in it.
			if (!Previews.Contains(FocusedCandidateId))
			{
				FocusedCandidateId = D->SelectedCandidateId;
				if (!Previews.Contains(FocusedCandidateId))
				{
					for (const FSurfaceCandidate& Candidate : D->Candidates)
					{
						if (!Candidate.bFullMaterial && Previews.Contains(Candidate.CandidateId))
						{
							FocusedCandidateId = Candidate.CandidateId;
						}
					}
				}
			}

			RebuildCandidates();
		}

		uint32 MaterialSignature = HashCombineFast(GetTypeHash(D->LastImport.Material.ToSoftObjectPath().ToString()),
			static_cast<uint32>(D->LastImport.bSuccess));
		for (const FSurfaceImportedMap& Map : D->LastImport.Maps)
		{
			MaterialSignature = HashCombineFast(MaterialSignature, static_cast<uint32>(Map.Type));
			MaterialSignature = HashCombineFast(MaterialSignature, GetTypeHash(Map.Texture.ToSoftObjectPath().ToString()));
		}
		for (const FString& Warning : D->LastImport.Warnings)
		{
			MaterialSignature = HashCombineFast(MaterialSignature, GetTypeHash(Warning));
		}
		MaterialSignature = HashCombineFast(MaterialSignature, GetTypeHash(D->LastImport.Error));
		if (MaterialSignature != LastMaterialSignature)
		{
			LastMaterialSignature = MaterialSignature;
			RebuildMaterial();
		}
	}
	else if (LastCandidateSignature != 0)
	{
		LastCandidateSignature = 0;
		LastMaterialSignature = MAX_uint32;
		RebuildCandidates();
		RebuildMaterial();
	}

	return EActiveTimerReturnType::Continue;
}

#undef LOCTEXT_NAMESPACE
