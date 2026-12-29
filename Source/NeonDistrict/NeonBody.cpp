#include "NeonBody.h"

#include "Engine/SkeletalMesh.h"
#include "ReferenceSkeleton.h"

bool UNeonBody::FindJoints()
{
	const USkeletalMesh* Mesh = GetSkeletalMeshAsset();
	if (Mesh != KnownMesh)
	{
		static const TCHAR* Names[JointCount] = {TEXT("Pelvis"), TEXT("Spine"), TEXT("Neck"), TEXT("L_Thigh"), TEXT("L_Calf"), TEXT("L_Foot"), TEXT("R_Thigh"), TEXT("R_Calf"), TEXT("R_Foot"),
			TEXT("L_UpperArm"), TEXT("L_Forearm"), TEXT("L_Hand"), TEXT("R_UpperArm"), TEXT("R_Forearm"), TEXT("R_Hand")};
		KnownMesh = Mesh;
		bFound = Mesh != nullptr;
		MovedBy.Reset();
		if (!Mesh)
		{
			return false;
		}
		const FReferenceSkeleton& Skeleton = Mesh->GetRefSkeleton();
		for (int32 Joint = 0; Joint < JointCount; ++Joint)
		{
			Joints[Joint] = Skeleton.FindBoneIndex(FName(Names[Joint]));
			bFound &= Joints[Joint] != INDEX_NONE;
		}
		for (int32 Bone = 0; Bone < Skeleton.GetNum(); ++Bone)
		{
			const int32 Parent = Skeleton.GetParentIndex(Bone);
			uint32 Bits = Parent == INDEX_NONE ? 0 : MovedBy[Parent];
			for (int32 Joint = 0; Joint < JointCount; ++Joint)
			{
				Bits |= Joints[Joint] == Bone ? 1u << Joint : 0;
			}
			MovedBy.Add(Bits);
		}
		if (bFound)
		{
			HipHeight = FMath::Clamp(Skeleton.GetRefBonePose()[Joints[Pelvis]].GetTranslation().Z, 60.0, 120.0);
		}
	}
	return bFound;
}

void UNeonBody::Turn(TArray<FTransform>& Bones, EJoint Joint, const FQuat& By) const
{
	const FVector Pivot = Bones[Joints[Joint]].GetLocation();
	for (int32 Bone = Joints[Joint]; Bone < Bones.Num(); ++Bone)
	{
		if (MovedBy[Bone] & 1u << Joint)
		{
			Bones[Bone].SetLocation(Pivot + By.RotateVector(Bones[Bone].GetLocation() - Pivot));
			Bones[Bone].SetRotation((By * Bones[Bone].GetRotation()).GetNormalized());
		}
	}
}

void UNeonBody::PutLimb(TArray<FTransform>& Bones, EJoint Upper, EJoint Lower, EJoint End, const FVector& Target, const FVector& Pole) const
{
	const FVector From = Bones[Joints[Upper]].GetLocation();
	const FVector Middle = Bones[Joints[Lower]].GetLocation();
	const double UpperLength = FVector::Dist(From, Middle);
	const double LowerLength = FVector::Dist(Middle, Bones[Joints[End]].GetLocation());
	const FVector Way = (Target - From).GetSafeNormal();
	const double Distance = FMath::Clamp(FVector::Dist(Target, From), FMath::Abs(UpperLength - LowerLength) + 1, UpperLength + LowerLength - 0.3);
	const FVector Side = (Pole - Way * (Pole | Way)).GetSafeNormal();
	if (UpperLength < 1 || LowerLength < 1 || Way.IsNearlyZero() || Side.IsNearlyZero())
	{
		return;
	}
	const double Cos = FMath::Clamp((UpperLength * UpperLength + Distance * Distance - LowerLength * LowerLength) / (2 * UpperLength * Distance), -1.0, 1.0);
	const FVector Joint = From + Way * (UpperLength * Cos) + Side * (UpperLength * FMath::Sqrt(1 - Cos * Cos));
	Turn(Bones, Upper, FQuat::FindBetweenVectors(Middle - From, Joint - From));
	Turn(Bones, Lower, FQuat::FindBetweenVectors(Bones[Joints[End]].GetLocation() - Joint, From + Way * Distance - Joint));
}

void UNeonBody::FinalizeBoneTransform()
{
	TArray<FTransform>& Bones = GetEditableComponentSpaceTransforms();
	if ((Bend.Squat > 0.005f || FMath::Abs(Bend.Bow) > 0.2f || Bend.Reach > 0.005f) && FindJoints() && Bones.Num() == MovedBy.Num())
	{
		const FTransform Feet[2] = {Bones[Joints[LeftFoot]], Bones[Joints[RightFoot]]};

		// The hips sink, and move back a little to keep the balance.
		const FVector Sink(-9 * Bend.Squat, 0, -HipHeight * 0.52 * Bend.Squat);
		for (int32 Bone = Joints[Pelvis]; Bone < Bones.Num(); ++Bone)
		{
			if (MovedBy[Bone] & 1u << Pelvis)
			{
				Bones[Bone].AddToTranslation(Sink);
			}
		}
		// Positive pitch looks up in Unreal, so bending forward is negative.
		Turn(Bones, Spine, FRotator(-Bend.Bow, 0, 0).Quaternion());
		Turn(Bones, Neck, FRotator(Bend.Bow * 0.75, 0, 0).Quaternion());

		// Feet stay where they were, knees go forward and slightly out.
		PutLimb(Bones, LeftThigh, LeftCalf, LeftFoot, Feet[0].GetLocation(), FVector(1, -0.18, 0.1));
		PutLimb(Bones, RightThigh, RightCalf, RightFoot, Feet[1].GetLocation(), FVector(1, 0.18, 0.1));
		Turn(Bones, LeftFoot, Feet[0].GetRotation() * Bones[Joints[LeftFoot]].GetRotation().Inverse());
		Turn(Bones, RightFoot, Feet[1].GetRotation() * Bones[Joints[RightFoot]].GetRotation().Inverse());

		if (Bend.Reach > 0.005f)
		{
			const FVector Goal = GetComponentTransform().InverseTransformPosition(Bend.Hands);
			for (const int32 Hand : {-1, 1})
			{
				const EJoint End = Hand < 0 ? LeftHand : RightHand;
				const FVector Target = FMath::Lerp(Bones[Joints[End]].GetLocation(), Goal + FVector(0, Hand * 24, 0), static_cast<double>(Bend.Reach));
				PutLimb(Bones, Hand < 0 ? LeftUpperArm : RightUpperArm, Hand < 0 ? LeftForearm : RightForearm, End, Target, FVector(-0.6, Hand * 0.6, -0.3));
			}
		}
	}
	Super::FinalizeBoneTransform();
}
