// The human surface for SurfaceForge: describe a surface, generate a few, look at them, keep one.
#pragma once

#include "CoreMinimal.h"
#include "SurfaceForgeTypes.h"
#include "Widgets/SCompoundWidget.h"

class USurfaceDefinition;
class UTexture2D;
class SVerticalBox;
class SWrapBox;

/**
 * One tab, and the whole loop in it.
 *
 * The panel deliberately owns no state that the definition asset does not already hold: it edits the
 * asset, asks the subsystem to work, and re-reads. That is what keeps it honest when the same
 * definition is driven from an agent tool at the same time - the panel cannot disagree with the asset,
 * because it has no opinion of its own to disagree with.
 */
class SSurfaceForgePanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SSurfaceForgePanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual ~SSurfaceForgePanel() override;

	/** The name the tab is registered under, shared with the module that registers it. */
	static const FName TabName;

	/**
	 * Open the tab on a particular surface - what double-clicking the asset does.
	 *
	 * A definition is not a page of fields to be read in a details panel; it is the thing the panel
	 * works on. So opening one opens the panel, rather than leaving somebody to open the tab and then
	 * find their asset again in a dropdown.
	 */
	static void OpenFor(USurfaceDefinition* Definition);

private:
	/** A candidate's base colour, fetched once and kept alive for the tile that draws it. */
	struct FPreview
	{
		TStrongObjectPtr<UTexture2D> Texture;
		TSharedPtr<FSlateBrush> Brush;
	};

	// --- the definition being worked on -----------------------------------------------------------
	void RefreshDefinitionList();
	void SetActiveDefinition(USurfaceDefinition* Definition);
	USurfaceDefinition* Active() const { return ActiveDefinition.Get(); }

	// --- building the surface ---------------------------------------------------------------------
	TSharedRef<SWidget> BuildDefinitionRow();
	TSharedRef<SWidget> BuildBrief();
	TSharedRef<SWidget> BuildControls();
	TSharedRef<SWidget> BuildActions();
	TSharedRef<SWidget> BuildFinish();
	TSharedRef<SWidget> BuildPlacement();
	TSharedRef<SWidget> BuildFocus();
	void RebuildCandidates();
	void RebuildMaterial();

	// --- doing the work ---------------------------------------------------------------------------
	FReply OnNewDefinition();
	FReply OnGenerate();
	FReply OnGraduate();
	FReply OnUseSelectedTexture();
	FReply OnImportLocal(bool bUseExistingMaps);
	FReply OnMakeMapsFromSwatch();
	FReply OnClearReference();
	FReply OnOpenMaterial();
	FReply OnSelectCandidate(FString CandidateId);
	FReply OnFocusCandidate(FString CandidateId);
	FReply OnOpenTexture(TWeakObjectPtr<UTexture2D> Texture);

	// --- reading back -----------------------------------------------------------------------------
	FText StatusText() const;
	FText EstimateText() const;
	FText ProviderStatusText() const;
	bool CanGenerate() const;

	/** The largest size the chosen provider will actually generate at. */
	int32 ProviderMaxResolution() const;
	bool CanGraduate() const;
	EActiveTimerReturnType Tick(double, float);

	void EnsurePreview(const FSurfaceCandidate& Candidate);

	TWeakObjectPtr<USurfaceDefinition> ActiveDefinition;
	TArray<TSharedPtr<FString>> DefinitionOptions;
	TArray<TSharedPtr<FString>> ProviderOptions;
	TArray<TSharedPtr<ESurfaceMaterialType>> MaterialTypeOptions;
	TSharedPtr<SWrapBox> CandidateTiles;
	TSharedPtr<SVerticalBox> MaterialBox;
	TSharedPtr<class FAssetThumbnail> MaterialThumbnail;
	TMap<FString, TSharedPtr<FPreview>> Previews;
	TMap<FString, TSharedPtr<FSlateBrush>> MapBrushes;
	TSet<FString> PreviewsRequested;

	/** The candidate the large preview is showing. Empty means the chosen one, or the newest. */
	FString FocusedCandidateId;

	FString Message;
	uint32 LastCandidateSignature = MAX_uint32;
	uint32 LastMaterialSignature = MAX_uint32;

	/** The panel currently on screen, so OpenFor can point an open tab at a different surface. */
	static TWeakPtr<SSurfaceForgePanel> Live;
};
