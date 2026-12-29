#include "NeonInstances.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/CollisionProfile.h"

ANeonInstances::ANeonInstances()
{
	Instances = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("Instances"));
	Instances->SetMobility(EComponentMobility::Static);
	RootComponent = Instances;
}

void ANeonInstances::Setup(UStaticMesh* Mesh, const TArray<FTransform>& Copies, const TArray<float>& CustomData, int32 NumbersPerCopy, bool bCollision, bool bCastShadow, float CullDistance)
{
	Instances->ClearInstances();
	Instances->SetStaticMesh(Mesh);
	Instances->SetNumCustomDataFloats(NumbersPerCopy);
	Instances->AddInstances(Copies, false, true);
	for (int32 Copy = 0; NumbersPerCopy > 0 && Copy < Copies.Num(); ++Copy)
	{
		if (CustomData.Num() >= (Copy + 1) * NumbersPerCopy)
		{
			Instances->SetCustomData(Copy, MakeArrayView(CustomData.GetData() + Copy * NumbersPerCopy, NumbersPerCopy), false);
		}
	}
	Instances->SetCollisionProfileName(bCollision ? UCollisionProfile::BlockAll_ProfileName : UCollisionProfile::NoCollision_ProfileName);
	Instances->SetCastShadow(bCastShadow);
	Instances->SetCullDistances(FMath::FloorToInt(CullDistance * 0.85f), FMath::FloorToInt(CullDistance));
	Instances->MarkRenderStateDirty();
}
