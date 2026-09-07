#include "SurfaceDefinition.h"

#include "SurfaceForgeSubsystem.h"

bool USurfaceDefinition::HasInput() const
{
	return !Prompt.TrimStartAndEnd().IsEmpty() || !ReferenceImage.IsNull();
}

bool USurfaceDefinition::IsBusy() const
{
	return Status == ESurfaceDefinitionStatus::Submitting
		|| Status == ESurfaceDefinitionStatus::Generating
		|| Status == ESurfaceDefinitionStatus::Downloading;
}

const FSurfaceCandidate* USurfaceDefinition::FindSelectedCandidatePtr() const
{
	return Candidates.FindByPredicate([this](const FSurfaceCandidate& Candidate)
	{
		return Candidate.CandidateId == SelectedCandidateId;
	});
}

FSurfaceCandidate USurfaceDefinition::GetSelectedCandidate() const
{
	if (const FSurfaceCandidate* Found = FindSelectedCandidatePtr())
	{
		return *Found;
	}
	return FSurfaceCandidate();
}

FSurfaceCandidate* USurfaceDefinition::FindCandidateMutable(const FString& CandidateId)
{
	return Candidates.FindByPredicate([&CandidateId](const FSurfaceCandidate& Candidate)
	{
		return Candidate.CandidateId == CandidateId;
	});
}

FSurfaceCandidate* USurfaceDefinition::FindCandidateByJobMutable(const FString& JobId)
{
	return Candidates.FindByPredicate([&JobId](const FSurfaceCandidate& Candidate)
	{
		return Candidate.JobId == JobId;
	});
}

void USurfaceDefinition::ApplySpec(const FSurfaceDefinitionSpec& Spec)
{
	Modify();
	Prompt = Spec.Prompt;
	ReferenceImage = Spec.ReferenceImage;
	ProviderId = Spec.ProviderId;
	ModelId = Spec.ModelId;
	Control = Spec.Control;
	Finish = Spec.Finish;
	MarkPackageDirty();
}

void USurfaceDefinition::GenerateCandidatesNow()
{
	FString Error;
	if (USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get())
	{
		if (Subsystem->GenerateCandidates(this, Error)) return;
	}
	else Error = TEXT("SurfaceForge is only available in the Unreal Editor.");
	Modify(); LastError = Error; MarkPackageDirty();
}

void USurfaceDefinition::GraduateSelectedCandidateNow()
{
	FString Error;
	if (USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get())
	{
		if (Subsystem->Graduate(this, Error)) return;
	}
	else Error = TEXT("SurfaceForge is only available in the Unreal Editor.");
	Modify(); LastError = Error; MarkPackageDirty();
}

void USurfaceDefinition::ImportSelectedCandidateNow()
{
	USurfaceForgeSubsystem* Subsystem = USurfaceForgeSubsystem::Get();
	const FSurfaceCandidate* Candidate = FindSelectedCandidatePtr();
	if (!Subsystem || !Candidate)
	{
		Modify(); LastError = Subsystem ? TEXT("Select a candidate first.")
			: TEXT("SurfaceForge is only available in the Unreal Editor."); MarkPackageDirty();
		return;
	}
	Subsystem->DownloadAndImport(this, Candidate->CandidateId, [](const FSurfaceImportOutcome&) {});
}
