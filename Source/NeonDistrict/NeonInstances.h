#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "NeonInstances.generated.h"

class UInstancedStaticMeshComponent;
class UStaticMesh;

/** Many copies of one mesh, for example every guard rail of a street. The scripts in Tools/unreal place them. */
UCLASS()
class ANeonInstances : public AActor
{
	GENERATED_BODY()

public:
	ANeonInstances();

	/** Custom data are free numbers per copy that the material can read, for example a color. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	void Setup(UStaticMesh* Mesh, const TArray<FTransform>& Copies, const TArray<float>& CustomData, int32 NumbersPerCopy, bool bCollision, bool bCastShadow, float CullDistance);

	UPROPERTY(VisibleAnywhere, Category = "Neon")
	TObjectPtr<UInstancedStaticMeshComponent> Instances;
};
