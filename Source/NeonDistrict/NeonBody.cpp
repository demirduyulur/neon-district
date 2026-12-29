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

void UNeonBody::Jump(TArray<FTransform>& Bones)
{
	if (!bInJump)
	{
		bInJump = true;
		bLeftLeads = Bones[Joints[LeftFoot]].GetLocation().X > Bones[Joints[RightFoot]].GetLocation().X;
	}
	const double Share = Bend.Air;
	const double Size = HipHeight / 90;
	// Three key poses: pushing off, the highest point, reaching for the ground
	const auto Along = [this](const FVector& Push, const FVector& Top, const FVector& Ground)
	{
		const double Half = FMath::SmoothStep(0.0, 1.0, static_cast<double>(FMath::Min(FMath::Abs(Bend.Flight), 1.0f)));
		return FMath::Lerp(Top, Bend.Flight < 0 ? Push : Ground, Half);
	};
	const auto Mix = [this](const FVector& Spot, const FVector& Stride) { return FMath::Lerp(Spot, Stride, static_cast<double>(Bend.Stride)); };

	for (const bool bLeft : {true, false})
	{
		const bool bLeads = bLeft == bLeftLeads;
		const double Out = bLeft ? -1 : 1;
		// Feet, seen from the hip joint
		const FVector Spot = bLeads ? Along({-4, 1, -88}, {17, 3, -58}, {13, 4, -82}) : Along({-10, 1, -86}, {-9, 3, -60}, {2, 4, -80});
		const FVector Stride = bLeads ? Along({26, 1, -60}, {41, 2, -56}, {27, 2, -82}) : Along({-37, 1, -76}, {-46, 2, -46}, {-17, 2, -66});
		const EJoint Thigh = bLeft ? LeftThigh : RightThigh;
		const EJoint Foot = bLeft ? LeftFoot : RightFoot;
		const FQuat Before = Bones[Joints[Foot]].GetRotation();
		const FVector Goal = Bones[Joints[Thigh]].GetLocation() + Mix(Spot, Stride) * FVector(Size, Out * Size, Size);
		PutLimb(Bones, Thigh, bLeft ? LeftCalf : RightCalf, Foot, FMath::Lerp(Bones[Joints[Foot]].GetLocation(), Goal, Share), FVector(1, Out * 0.12, 0.15));
		// The toes push off, hang down behind, and come up before the ground.
		const double Toes = Mix(Along({-38, 0, 0}, {-20, 0, 0}, {4, 0, 0}), bLeads ? Along({-14, 0, 0}, {-4, 0, 0}, {12, 0, 0}) : Along({-48, 0, 0}, {-62, 0, 0}, {-34, 0, 0})).X;
		const FQuat After = FRotator(Toes, 0, 0).Quaternion() * Before;
		Turn(Bones, Foot, FQuat::Slerp(Bones[Joints[Foot]].GetRotation(), After, Share) * Bones[Joints[Foot]].GetRotation().Inverse());

		// Hands, seen from the shoulder. In a stride the arm swings against the leg of its side.
		const FVector SpotHand = Along({27, 7, 12}, {21, 24, -16}, {25, 23, -29});
		const FVector StrideHand = bLeads ? Along({-20, 12, -36}, {-31, 20, -24}, {-6, 26, -34}) : Along({32, 1, -4}, {35, 6, -9}, {29, 18, -23});
		const double Row = FMath::Clamp((Bend.AirSeconds - 0.8) * 2, 0.0, 1.0);
		const double Round = Bend.AirSeconds * 9 + (bLeft ? PI : 0);
		const FVector Fall(18 * FMath::Cos(Round), 30, 6 + 18 * FMath::Sin(Round));
		const EJoint Arm = bLeft ? LeftUpperArm : RightUpperArm;
		const EJoint Hand = bLeft ? LeftHand : RightHand;
		const FVector HandGoal = Bones[Joints[Arm]].GetLocation() + FMath::Lerp(Mix(SpotHand, StrideHand), Fall, Row) * FVector(Size, Out * Size, Size);
		PutLimb(Bones, Arm, bLeft ? LeftForearm : RightForearm, Hand, FMath::Lerp(Bones[Joints[Hand]].GetLocation(), HandGoal, Share), FVector(-0.55, Out * 0.55, -0.6));
	}
}

void UNeonBody::FinalizeBoneTransform()
{
	TArray<FTransform>& Bones = GetEditableComponentSpaceTransforms();
	bInJump &= Bend.Air > 0.005f;
	if ((Bend.Squat > 0.005f || FMath::Abs(Bend.Bow) > 0.2f || Bend.Reach > 0.005f || Bend.Air > 0.005f) && FindJoints() && Bones.Num() == MovedBy.Num())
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

		if (Bend.Air > 0.005f)
		{
			Jump(Bones);
		}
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
