#pragma once

#include "CoreMinimal.h"
#include "SurfaceForgeTypes.h"

class USurfaceDefinition;

/** Validates a local map set and a compatible master before writing a fresh texture/material set. */
class SURFACEFORGE_API FSurfaceMaterialImporter
{
public:
	/** Offline once candidate maps have local file paths. Never mutates any prior output. */
	static FSurfaceImportOutcome Import(USurfaceDefinition* Definition, const FSurfaceCandidate& Candidate);
};
