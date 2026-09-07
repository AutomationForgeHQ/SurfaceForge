#include "SSurfaceForgePanel.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "ContentBrowserModule.h"
#include "Editor.h"
#include "Engine/Texture2D.h"
#include "HttpModule.h"
#include "IContentBrowserSingleton.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "ISurfaceProvider.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "Styling/AppStyle.h"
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

	static FText StatusLabel(ESurfaceJobStatus Status)
	{
		switch (Status)
		{
		case ESurfaceJobStatus::Queued:    return LOCTEXT("Queued", "queued");
		case ESurfaceJobStatus::Running:   return LOCTEXT("Running", "generating");
		case ESurfaceJobStatus::Succeeded: return LOCTEXT("Done", "ready");
		case ESurfaceJobStatus::Failed:    return LOCTEXT("Failed", "failed");
		default:                           return LOCTEXT("Cancelled", "cancelled");
		}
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

	if (const UEnum* Types = StaticEnum<ESurfaceMaterialType>())
	{
		for (int32 Index = 0; Index < Types->NumEnums() - 1; ++Index)
		{
			MaterialTypeOptions.Add(MakeShared<FString>(Types->GetNameStringByIndex(Index)));
		}
	}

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
						SurfacePanel::Group(LOCTEXT("Candidates", "Previews"),
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 8)[ BuildFocus() ]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SAssignNew(CandidateTiles, SWrapBox).UseAllottedSize(true)
							])
					]

					// The material: what the chosen one became. A different kind of thing, so a
					// different place - mixing a finished material in among the candidates is what
					// made this confusing.
					+ SScrollBox::Slot().Padding(0, 0, 8, 0)
					[
						SurfacePanel::Group(LOCTEXT("Material", "Material"),
							SAssignNew(MaterialBox, SVerticalBox))
					]
				]

				+ SSplitter::Slot().Value(0.38f)
				[
					SNew(SScrollBox)
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildDefinitionRow() ]
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildBrief() ]
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildControls() ]
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildFinish() ]
					+ SScrollBox::Slot().Padding(0, 0, 0, 8)[ BuildActions() ]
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
	Previews.Reset();
	PreviewsRequested.Reset();
	MapBrushes.Reset();
	FocusedCandidateId.Reset();
	LastCandidateSignature = -1;
	LastMaterialSignature = -1;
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
						return LOCTEXT("NoRef", "Reference photo: none - generating from the text above");
					}
					return FText::Format(LOCTEXT("RefIs", "Reference photo: {0}"),
						FText::FromString(D->ReferenceImage.ToSoftObjectPath().GetAssetName()));
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
			[
				SNew(SButton).Text(LOCTEXT("UseSelected", "Use Content Browser selection"))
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
		]);
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildControls()
{
	return SurfacePanel::Group(LOCTEXT("How", "How to make it"),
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
					"The size the model generates at, not necessarily the size you end up with. Each "
					"provider has its own ceiling - StableMaterials makes 512 and nothing larger, so "
					"asking for more used to hand back 512 without saying so."))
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
	return SurfacePanel::Group(LOCTEXT("Finish", "What it becomes"),
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
			[ SNew(STextBlock).Text(LOCTEXT("Kind", "Kind")) ]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(SComboBox<TSharedPtr<FString>>)
				.OptionsSource(&MaterialTypeOptions)
				.ToolTipText(LOCTEXT("KindTip",
					"What kind of material the maps are wired into. Decal gets its own master - deferred "
					"decal domain, translucent, with an opacity input - so a surface meant to be projected "
					"onto geometry behaves like one. The other kinds share the metalness master today."))
				.OnGenerateWidget_Lambda([](TSharedPtr<FString> In)
				{
					return SNew(STextBlock).Text(FText::FromString(*In));
				})
				.OnSelectionChanged_Lambda([this](TSharedPtr<FString> In, ESelectInfo::Type)
				{
					if (!In.IsValid() || !Active()) { return; }
					if (const UEnum* Types = StaticEnum<ESurfaceMaterialType>())
					{
						const int64 Value = Types->GetValueByNameString(*In);
						if (Value != INDEX_NONE)
						{
							Active()->Finish.MaterialType = static_cast<ESurfaceMaterialType>(Value);
							Active()->MarkPackageDirty();
						}
					}
				})
				[
					SNew(STextBlock).Text_Lambda([this]
					{
						const USurfaceDefinition* D = Active();
						if (!D) { return FText::GetEmpty(); }
						const UEnum* Types = StaticEnum<ESurfaceMaterialType>();
						return Types ? Types->GetDisplayNameTextByValue(static_cast<int64>(D->Finish.MaterialType))
							: FText::GetEmpty();
					})
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
			[ SNew(STextBlock).Text(LOCTEXT("Upscale", "Enlarge final")) ]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(SSpinBox<int32>).MinValue(0).MaxValue(4).Delta(2)
				.ToolTipText(LOCTEXT("UpscaleTip",
					"Enlarge the graduated material after it is generated: 0 keeps the generated size, 2 "
					"and 4 multiply it. Previews are never enlarged - there is no sense paying to enlarge "
					"something you are about to discard. Only the hosted provider can do this."))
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
			[ SNew(STextBlock).Text(LOCTEXT("Width", "Covers (cm)")) ]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(SSpinBox<float>).MinValue(1.f).MaxValue(2000.f).Delta(1.f)
				.ToolTipText(LOCTEXT("WidthTip",
					"How much of the world one tile covers. It is written into the material instance, so "
					"the same surface can be a floor plate or a wall panel without regenerating it."))
				.Value_Lambda([this] { return Active() ? Active()->Finish.PhysicalWidthCm : 100.f; })
				.OnValueChanged_Lambda([this](float V)
				{
					if (Active()) { Active()->Finish.PhysicalWidthCm = V; Active()->MarkPackageDirty(); }
				})
			]
		]);
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildActions()
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().VAlign(VAlign_Center).FillWidth(1.f)
		[
			SNew(STextBlock).Text(this, &SSurfaceForgePanel::EstimateText)
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
		[
			SNew(SButton).Text(LOCTEXT("Generate", "Generate previews"))
				.ToolTipText(LOCTEXT("GenerateTip",
					"Make the chosen number of variants, base colour only. Each gets its own seed, so the one "
					"you keep can be reproduced exactly."))
				.IsEnabled(this, &SSurfaceForgePanel::CanGenerate)
				.OnClicked(this, &SSurfaceForgePanel::OnGenerate)
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
		[
			SNew(SButton).Text(LOCTEXT("Graduate", "Graduate chosen"))
				.ToolTipText(LOCTEXT("GraduateTip",
					"Replay the chosen preview's seed at full quality, fetch every map, and import a material."))
				.IsEnabled(this, &SSurfaceForgePanel::CanGraduate)
				.OnClicked(this, &SSurfaceForgePanel::OnGraduate)
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(6, 0, 0, 0)
		[
			SNew(SButton).Text(LOCTEXT("OpenMat", "Open material"))
				.IsEnabled_Lambda([this] { return Active() && !Active()->LastImport.Material.IsNull(); })
				.OnClicked(this, &SSurfaceForgePanel::OnOpenMaterial)
		];
}

TSharedRef<SWidget> SSurfaceForgePanel::BuildFocus()
{
	// One large preview, because a 128px swatch is enough to tell four rusts apart and not enough to
	// judge one. Clicking any tile puts it here.
	return SNew(SHorizontalBox)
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
					return LOCTEXT("PickToLook", "Click a preview to see it larger.");
				}
				return FText::Format(LOCTEXT("FocusFmt", "seed {0}  -  {1}  -  {2}"),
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
	TWeakPtr<SSurfaceForgePanel> Weak = SharedThis(this);

	auto Accept = [Weak, Id](const TArray<uint8>& Bytes)
	{
		TSharedPtr<SSurfaceForgePanel> Panel = Weak.Pin();
		if (!Panel.IsValid()) { return; }
		if (UTexture2D* Texture = SurfacePanel::DecodeToTexture(Bytes))
		{
			TSharedPtr<FPreview> Preview = MakeShared<FPreview>();
			Preview->Texture.Reset(Texture);
			Preview->Brush = MakeShared<FSlateBrush>();
			Preview->Brush->SetResourceObject(Texture);
			Preview->Brush->ImageSize = FVector2D(128, 128);
			Panel->Previews.Add(Id, Preview);
			Panel->LastCandidateSignature = -1;
		}
	};

	// The vault copy first - it is on disk, it does not expire, and it costs nothing to read.
	if (!Base->AbsoluteLocalPath.IsEmpty() && FPaths::FileExists(Base->AbsoluteLocalPath))
	{
		TArray<uint8> Bytes;
		if (FFileHelper::LoadFileToArray(Bytes, *Base->AbsoluteLocalPath)) { Accept(Bytes); }
		return;
	}

	if (Base->SourceUrl.IsEmpty()) { return; }
	const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
	Request->SetVerb(TEXT("GET"));
	Request->SetURL(Base->SourceUrl);
	Request->OnProcessRequestComplete().BindLambda(
		[Accept](FHttpRequestPtr, FHttpResponsePtr Response, bool bOk)
		{
			if (bOk && Response.IsValid() && Response->GetResponseCode() == 200) { Accept(Response->GetContent()); }
		});
	Request->ProcessRequest();
}

void SSurfaceForgePanel::RebuildCandidates()
{
	if (!CandidateTiles.IsValid()) { return; }
	CandidateTiles->ClearChildren();

	const USurfaceDefinition* D = Active();
	if (!D || D->Candidates.Num() == 0)
	{
		CandidateTiles->AddSlot().Padding(4)
		[
			SNew(STextBlock).AutoWrapText(true)
				.Text(LOCTEXT("NoCandidates",
					"No previews yet. Describe a surface above, or point it at a photo, and press Generate."))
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
				.Text(SurfacePanel::StatusLabel(Candidate.Status))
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
						.ToolTipText(LOCTEXT("EnlargeTip", "Show this one in the large preview."))
						.OnClicked(this, &SSurfaceForgePanel::OnFocusCandidate, Id)
						[
							SNew(SBox).HeightOverride(128).WidthOverride(128)[ Face ]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
					[
						SNew(STextBlock)
							.Text(FText::Format(LOCTEXT("SeedFmt", "seed {0}{1}"),
								FText::AsNumber(Candidate.Seed),
								Candidate.bFullMaterial ? LOCTEXT("Full", "  (full)") : FText::GetEmpty()))
							.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 4, 0, 0)
					[
						SNew(SButton)
							.Text(bChosen ? LOCTEXT("Chosen", "chosen") : LOCTEXT("Choose", "Choose"))
							.IsEnabled(Candidate.Status == ESurfaceJobStatus::Succeeded && !bChosen)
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

	const USurfaceDefinition* D = Active();
	const bool bHave = D && D->LastImport.bSuccess && D->LastImport.Maps.Num() > 0;
	if (!bHave)
	{
		MaterialBox->AddSlot().AutoHeight()
		[
			SNew(STextBlock).AutoWrapText(true)
				.Text(LOCTEXT("NoMaterial",
					"No material yet. Choose a preview and graduate it - that replays its seed at full "
					"quality and imports every map."))
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
		];
		return;
	}

	MaterialBox->AddSlot().AutoHeight().Padding(0, 0, 0, 6)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			SNew(STextBlock).Text(FText::FromString(
				D->LastImport.Material.IsNull()
					? TEXT("textures imported, no material instance")
					: D->LastImport.Material.ToSoftObjectPath().GetAssetName()))
		]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton).Text(LOCTEXT("OpenMaterial2", "Open material"))
				.IsEnabled(!D->LastImport.Material.IsNull())
				.OnClicked(this, &SSurfaceForgePanel::OnOpenMaterial)
		]
	];

	const TSharedRef<SWrapBox> Maps = SNew(SWrapBox).UseAllottedSize(true);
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
	LastCandidateSignature = -1;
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
		if (UObject* Material = D->LastImport.Material.LoadSynchronous())
		{
			GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Material);
		}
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
			const int32 Max = Provider->GetCaps().MaxResolution;
			if (Max > 0) { return Max; }
		}
	}
	return 2048;
}

bool SSurfaceForgePanel::CanGenerate() const
{
	const USurfaceDefinition* D = Active();
	return D && (!D->Prompt.IsEmpty() || !D->ReferenceImage.IsNull())
		&& D->Status != ESurfaceDefinitionStatus::Generating
		&& D->Status != ESurfaceDefinitionStatus::Submitting;
}

bool SSurfaceForgePanel::CanGraduate() const
{
	const USurfaceDefinition* D = Active();
	return D && !D->SelectedCandidateId.IsEmpty()
		&& D->Status != ESurfaceDefinitionStatus::Generating
		&& D->Status != ESurfaceDefinitionStatus::Downloading;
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

	TSharedPtr<ISurfaceProvider> Provider = S->ResolveProvider(D);
	if (!Provider.IsValid()) { return FText::GetEmpty(); }

	// Two prices, because they are genuinely different and the difference is the whole point: previews
	// are cheap and plural, the material is one and can be an order of magnitude dearer.
	FSurfaceGenerationControl Preview = D->Control;
	Preview.bGenerateOnlyBaseColor = true;

	FSurfaceGenerationControl Final = D->Control;
	Final.bGenerateOnlyBaseColor = false;
	Final.Variants = 1;

	return FText::FromString(FString::Printf(
		TEXT("Generate  -  %s") LINE_TERMINATOR TEXT("Graduate  -  %s"),
		*Provider->DescribeCost(Preview, false), *Provider->DescribeCost(Final, true)));
}

FText SSurfaceForgePanel::StatusText() const
{
	const USurfaceDefinition* D = Active();
	if (!D) { return FText::FromString(Message); }

	if (!D->LastError.IsEmpty()) { return FText::FromString(D->LastError); }

	const UEnum* Enum = StaticEnum<ESurfaceDefinitionStatus>();
	FString Line = FString::Printf(TEXT("%s  -  %s"), *D->GetName(),
		*Enum->GetDisplayNameTextByValue(static_cast<int64>(D->Status)).ToString());
	if (!Message.IsEmpty()) { Line += TEXT("  -  ") + Message; }
	return FText::FromString(Line);
}

EActiveTimerReturnType SSurfaceForgePanel::Tick(double, float)
{
	const USurfaceDefinition* D = Active();
	if (D)
	{
		for (const FSurfaceCandidate& Candidate : D->Candidates)
		{
			if (Candidate.Status == ESurfaceJobStatus::Succeeded) { EnsurePreview(Candidate); }
		}

		// A cheap "has anything changed" test, so the tiles rebuild when they need to and not twice a
		// second while nothing is happening.
		int32 Signature = D->Candidates.Num() * 31 + Previews.Num() * 7919
			+ static_cast<int32>(GetTypeHash(D->SelectedCandidateId));
		for (const FSurfaceCandidate& Candidate : D->Candidates)
		{
			Signature = Signature * 31 + static_cast<int32>(Candidate.Status)
				+ static_cast<int32>(Candidate.Progress * 100.f);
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

		const int32 MaterialSignature = D->LastImport.Maps.Num() * 31
			+ (D->LastImport.bSuccess ? 1 : 0)
			+ static_cast<int32>(GetTypeHash(D->LastImport.Material.ToSoftObjectPath().ToString()));
		if (MaterialSignature != LastMaterialSignature)
		{
			LastMaterialSignature = MaterialSignature;
			RebuildMaterial();
		}
	}
	else if (LastCandidateSignature != 0)
	{
		LastCandidateSignature = 0;
		LastMaterialSignature = -1;
		RebuildCandidates();
		RebuildMaterial();
	}

	return EActiveTimerReturnType::Continue;
}

#undef LOCTEXT_NAMESPACE
