#pragma once

#include "CoreMinimal.h"
#include "SurfaceForgeTypes.h"

class USurfaceDefinition;

/** Turns downloaded map files into configured Unreal textures and a material instance. */
class SURFACEFORGE_API FSurfaceMaterialImporter
{
public:
	static FSurfaceImportOutcome Import(USurfaceDefinition* Definition, const FSurfaceCandidate& Candidate);
};
