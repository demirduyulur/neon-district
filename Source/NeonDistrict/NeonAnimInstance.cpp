#include "NeonAnimInstance.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimNodeBase.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "NeonLooks.h"

namespace
{
	/** Groups of bones that get their pose from the same animation. */
	enum EPart : uint8
	{
		Legs,
		Back,
		Skull,
		LeftArm,
		RightArm,
		PartCount
	};

	/** The bones that get moved by hand after the animations. */
	enum EBone : uint8
	{
		Pelvis,
		Spine,
		Spine2,
		Neck,
		Head,
		LeftEye,
		RightEye,
		LeftLid,
		RightLid,
		LeftUpperArm,
		LeftForearm,
		LeftHandBone,
		RightUpperArm,
		RightForearm,
		RightHandBone,
		BoneCount
	};

	const TCHAR* const BoneNames[BoneCount] = {
		TEXT("Pelvis"), TEXT("Spine"), TEXT("Spine2"), TEXT("Neck"), TEXT("Head"), TEXT("LEye"), TEXT("REye"), TEXT("LEyeBlinkTop"), TEXT("REyeBlinkTop"),
		TEXT("L_UpperArm"), TEXT("L_Forearm"), TEXT("L_Hand"), TEXT("R_UpperArm"), TEXT("R_Forearm"), TEXT("R_Hand") };

	using FWeights = float[PartCount];

	constexpr float FadeTime = 0.3f;

	/** Moves that are cut short, because the original goes on for too long. In seconds. */
	struct FCut
	{
		const TCHAR* Name;
		float Start;
		float End;
	};
	constexpr FCut Cuts[] = { { TEXT("KnockDoor"), 0.5f, 4.2f }, { TEXT("Work"), 0.0f, 6.0f } };
}

/** One animation that runs. */
struct FNeonPlaying
{
	const FNeonMove* Move = nullptr;
	float Time = 0;
	float Weight = 0;
	/** The pose this belongs to, so that the next loop can follow. */
	ENeonPose Pose = ENeonPose::Stand;
};

/** Everything that happens on worker threads: first Update moves the clocks, then Evaluate mixes the pose of the frame. */
struct FNeonAnimProxy : public FAnimInstanceProxy
{
	explicit FNeonAnimProxy(UAnimInstance* Instance)
		: FAnimInstanceProxy(Instance)
	{
	}

protected:
	virtual void Initialize(UAnimInstance* Instance) override
	{
		FAnimInstanceProxy::Initialize(Instance);
		Moves = nullptr;
		Parts.Reset();
		Bones.Init(INDEX_NONE, BoneCount);
		const USkeletalMeshComponent* Component = Instance->GetSkelMeshComponent();
		const USkeletalMesh* Mesh = Component ? Component->GetSkeletalMeshAsset() : nullptr;
		if (!Mesh)
		{
			return;
		}
		const FReferenceSkeleton& Skeleton = Mesh->GetRefSkeleton();
		for (int32 Bone = 0; Bone < Skeleton.GetNum(); ++Bone)
		{
			const FString Name = Skeleton.GetBoneName(Bone).ToString();
			const int32 Parent = Skeleton.GetParentIndex(Bone);
			EPart Part = Parent == INDEX_NONE ? Legs : static_cast<EPart>(Parts[Parent]);
			if (Name == TEXT("Spine"))
			{
				Part = Back;
			}
			else if (Name == TEXT("Neck"))
			{
				Part = Skull;
			}
			else if (Name == TEXT("L_Clavicle"))
			{
				Part = LeftArm;
			}
			else if (Name == TEXT("R_Clavicle"))
			{
				Part = RightArm;
			}
			Parts.Add(Part);
		}
		for (int32 Bone = 0; Bone < BoneCount; ++Bone)
		{
			Bones[Bone] = Skeleton.FindBoneIndex(FName(BoneNames[Bone]));
		}
		Grip.Reset();
		for (int32 Finger = 1; Finger < 5; ++Finger)
		{
			for (const TCHAR* Side : { TEXT("L"), TEXT("R") })
			{
				const FString Name = FString::Printf(TEXT("%s_Finger%d"), Side, Finger);
				Grip.Add({ Skeleton.FindBoneIndex(FName(Name)), 0.75f });
				Grip.Add({ Skeleton.FindBoneIndex(FName(Name + TEXT("1"))), 0.95f });
				Grip.Add({ Skeleton.FindBoneIndex(FName(Name + TEXT("2"))), 0.7f });
			}
		}
		if (Bones[Pelvis] != INDEX_NONE)
		{
			PelvisHeight = Skeleton.GetRefBonePose()[Bones[Pelvis]].GetTranslation().Z;
		}
	}

	virtual void PreUpdate(UAnimInstance* Instance, float DeltaSeconds) override
	{
		FAnimInstanceProxy::PreUpdate(Instance, DeltaSeconds);
		UNeonAnimInstance* Person = CastChecked<UNeonAnimInstance>(Instance);
		const USkeletalMeshComponent* Component = Person->GetSkelMeshComponent();
		const FTransform& Place = Component->GetComponentTransform();
		const float Size = FMath::Max(Place.GetScale3D().Z, 0.1);
		const float Yaw = Place.Rotator().Yaw;
		if (!Moves)
		{
			if (const UNeonLooks* Looks = UNeonLooks::Get())
			{
				Moves = &Looks->GetMoves(Person->bFemale);
				Usual = Looks->FindMove(Person->Walk);
				Dice.Initialize(Person->Seed * 7919 + 13);
				PickWays();
				Phase = Dice.FRand();
			}
			LastYaw = Yaw;
		}
		if (DeltaSeconds > UE_KINDA_SMALL_NUMBER)
		{
			Turning = FMath::FindDeltaAngleDegrees(LastYaw, Yaw) / DeltaSeconds;
			LastYaw = Yaw;
		}
		Speed = Person->Speed / Size;
		Posture = Person->Pose;
		Look = Person->Look;
		LeftHand = Person->LeftHand;
		RightHand = Person->RightHand;
		if (Person->bOnceChanged && Moves)
		{
			Person->bOnceChanged = false;
			const FNeonMove* Wanted = Moves->Once.Find(Person->Once);
			if (Wanted)
			{
				Once = { Wanted, 0, Once.Weight };
				OnceRate = Person->OnceRate;
				OnceEnd = Wanted->Sequence->GetPlayLength();
				for (const FCut& Cut : Cuts)
				{
					if (Person->Once == Cut.Name)
					{
						Once.Time = Cut.Start;
						OnceEnd = FMath::Min(OnceEnd, Cut.End);
					}
				}
			}
			else
			{
				OnceEnd = 0;
			}
		}
	}

	virtual void PostUpdate(UAnimInstance* Instance) const override
	{
		FAnimInstanceProxy::PostUpdate(Instance);
		UNeonAnimInstance* Person = CastChecked<UNeonAnimInstance>(Instance);
		if (!Person->bOnceChanged)
		{
			Person->bPlayingOnce = Once.Move && Once.Time < OnceEnd;
		}
	}

	virtual void Update(float DeltaSeconds) override
	{
		if (!Moves || Ways.IsEmpty())
		{
			return;
		}
		const float Step = FMath::Min(DeltaSeconds, 0.25f);
		UpdateStanding(Step);
		UpdateWalking(Step);

		if (Once.Move)
		{
			Once.Time += Step * OnceRate;
			const bool bEnding = Once.Time > OnceEnd - FadeTime * OnceRate;
			Once.Weight = FMath::FInterpConstantTo(Once.Weight, bEnding ? 0 : 1, Step, 1 / FadeTime);
			if (bEnding && Once.Weight <= 0)
			{
				Once = {};
			}
		}

		// Into a curve like a motorcycle, but much less. Standing people only turn their heads.
		const float Sideways = FMath::DegreesToRadians(Turning) * Shown / 981;
		LeanSide = FMath::FInterpTo(LeanSide, FMath::Clamp(FMath::Atan(Sideways) * 0.7f, -0.2f, 0.2f), Step, 6);
		const float Push = (Speed - LastSpeed) / FMath::Max(Step, 0.001f);
		LastSpeed = Speed;
		LeanFront = FMath::FInterpTo(LeanFront, FMath::Clamp(Push / 981 * 0.25f, -0.09f, 0.12f), Step, 5);

		const float AheadInCurve = FMath::Clamp(Turning * 0.18f, -35, 35);
		ShownLook = FMath::Vector2DInterpTo(FVector2D(ShownLook), FVector2D(FMath::Clamp(Look.X + (Shown > 20 ? AheadInCurve : 0), -75, 75), FMath::Clamp(Look.Y, -40.f, 35.f)), Step, 5);

		Blink -= Step;
		if (Blink < 0)
		{
			Blink = Dice.FRandRange(1.8f, 5.5f);
		}
	}

	virtual bool Evaluate(FPoseContext& Output) override
	{
		Output.ResetToRefPose();
		if (!Moves || Standing.IsEmpty() || Ways.IsEmpty() || Parts.IsEmpty())
		{
			return true;
		}
		const FBoneContainer& Container = Output.Pose.GetBoneContainer();
		// Where the bones of the mesh are in this level of detail
		int32 At[BoneCount];
		for (int32 Bone = 0; Bone < BoneCount; ++Bone)
		{
			At[Bone] = Bones[Bone] == INDEX_NONE ? INDEX_NONE : Container.MakeCompactPoseIndex(FMeshPoseBoneIndex(Bones[Bone])).GetInt();
		}

		const float Walking = GetWalking();
		// Reading an animation is the expensive part. Nobody needs the standing pose under a full walk or gesture.
		const bool bArms = PhoneWeight > 0 || Standing.ContainsByPredicate([](const FNeonPlaying& Playing) { return Playing.Pose == ENeonPose::Umbrella; });
		const bool bOnlyWalk = Walking >= 1 && !bArms;
		const bool bOnlyShort = Once.Weight >= 1 && Walking <= 0 && !bArms;
		float Holding = 0;
		float Driving = 0;
		if (!bOnlyWalk && !bOnlyShort)
		{
			for (int32 Layer = 0; Layer < Standing.Num(); ++Layer)
			{
				const FNeonPlaying& Playing = Standing[Layer];
				const float Weight = Layer == 0 ? 1 : FMath::SmoothStep(0.f, 1.f, Playing.Weight);
				if (Layer == 0)
				{
					Sample(*Playing.Move, Playing.Time, Output, At[Pelvis]);
				}
				else
				{
					FPoseContext Next(Output);
					Sample(*Playing.Move, Playing.Time, Next, At[Pelvis]);
					Mix(Output.Pose, Next.Pose, Weight);
				}
				Holding = FMath::Lerp(Holding, Playing.Pose == ENeonPose::Umbrella ? 1.f : 0.f, Weight);
				Driving = FMath::Lerp(Driving, Playing.Pose == ENeonPose::Sit ? 1.f : 0.f, Weight);
			}
		}

		// The umbrella stays upright, no matter how the body sways
		const bool bHold = Holding > 0.01f && At[LeftHandBone] != INDEX_NONE;
		const FQuat HoldTurn = bHold ? InBody(Output.Pose, At[LeftHandBone]).GetRotation() : FQuat::Identity;

		if (bOnlyWalk)
		{
			SampleWalk(Output, At[Pelvis]);
		}
		else if (Walking > 0)
		{
			FPoseContext Walk(Output);
			SampleWalk(Walk, At[Pelvis]);
			const float Texting = PhoneWeight * Walking;
			const FWeights Weights = { Walking, Walking, Walking - Texting * 0.8f, Walking * (1 - Holding), Walking - Texting };
			Mix(Output.Pose, Walk.Pose, Weights);
		}
		if (Once.Move && Once.Weight > 0)
		{
			FPoseContext Short(Output);
			Sample(*Once.Move, Once.Time, Short, At[Pelvis]);
			const float Weight = FMath::SmoothStep(0.f, 1.f, Once.Weight);
			const float Still = Weight * FMath::Max(0.f, 1 - Walking * 2);
			const FWeights Weights = { Still, FMath::Max(Still, Weight * 0.5f), FMath::Max(Still, Weight * 0.7f), Weight * (1 - Holding), Weight };
			Mix(Output.Pose, Short.Pose, Weights);
		}

		// Bones keep the length they have in this person's mesh
		for (const FCompactPoseBoneIndex Bone : Output.Pose.ForEachBoneIndex())
		{
			if (Bone.GetInt() != At[Pelvis])
			{
				Output.Pose[Bone].SetTranslation(Container.GetRefPoseTransform(Bone).GetTranslation());
			}
		}
		Finish(Output.Pose, At, Walking, bHold ? Holding : 0, HoldTurn, Driving);
		return true;
	}

private:
	/** The clips from slow to fast, with this person's own walk in the middle. */
	void PickWays()
	{
		Ways.Reset();
		for (const FNeonMove& Way : Moves->Ways)
		{
			// The person's usual walk takes the place of the walks around it
			if (!Usual || Way.Speed < Usual->Speed * 0.86f || Way.Speed > Usual->Speed * 1.2f)
			{
				Ways.Add(&Way);
			}
		}
		if (Usual)
		{
			Ways.Add(Usual);
			Ways.Sort([](const FNeonMove& A, const FNeonMove& B) { return A.Speed < B.Speed; });
		}
	}

	void Start(ENeonPose NewPose)
	{
		const TArray<FNeonMove>& Choices = Moves->Poses[static_cast<int32>(NewPose)];
		if (Choices.IsEmpty())
		{
			return;
		}
		const FNeonPlaying* Last = Standing.IsEmpty() ? nullptr : &Standing.Last();
		int32 Choice = Dice.RandHelper(Choices.Num());
		if (Last && Last->Move == &Choices[Choice])
		{
			Choice = (Choice + 1) % Choices.Num();
		}
		FNeonPlaying& Playing = Standing.AddDefaulted_GetRef();
		Playing.Move = &Choices[Choice];
		Playing.Pose = NewPose;
		// Everybody starts somewhere else, so that a crowd doesn't move in step
		Playing.Time = Standing.Num() == 1 ? Dice.FRand() * Playing.Move->Sequence->GetPlayLength() : 0;
		Playing.Weight = Standing.Num() == 1 ? 1 : 0;
		if (Standing.Num() > 4)
		{
			Standing.RemoveAt(0);
		}
	}

	void UpdateStanding(float Step)
	{
		if (Standing.IsEmpty() || Standing.Last().Pose != Posture)
		{
			if (Moves->Poses[static_cast<int32>(Posture)].IsEmpty() && !Standing.IsEmpty())
			{
				Standing.Last().Pose = Posture; // There is no such pose. Stay as you are.
			}
			else
			{
				Start(Moves->Poses[static_cast<int32>(Posture)].IsEmpty() ? ENeonPose::Stand : Posture);
			}
		}
		for (FNeonPlaying& Playing : Standing)
		{
			Playing.Time += Step;
			Playing.Weight = FMath::Min(1.f, Playing.Weight + Step / FadeTime);
		}
		if (Standing.IsEmpty())
		{
			return;
		}
		const FNeonPlaying& Top = Standing.Last();
		if (Top.Weight >= 1 && Standing.Num() > 1)
		{
			Standing.RemoveAt(0, Standing.Num() - 1);
		}
		FNeonPlaying& Now = Standing.Last();
		const float Length = Now.Move->Sequence->GetPlayLength();
		if (Now.Time >= Length)
		{
			if (Moves->Poses[static_cast<int32>(Now.Pose)].Num() > 1)
			{
				Now.Time = Length;
				Start(Now.Pose);
			}
			else
			{
				Now.Time = FMath::Fmod(Now.Time, Length);
			}
		}
		PhoneWeight = FMath::FInterpConstantTo(PhoneWeight, Posture == ENeonPose::Phone ? 1 : 0, Step, 1 / FadeTime);
	}

	void UpdateWalking(float Step)
	{
		// Turning on the spot takes small steps
		const float Wanted = FMath::Max(FMath::Abs(Speed), FMath::Min(55.f, FMath::Max(0.f, FMath::Abs(Turning) - 25) * 0.45f));
		if (Wanted > 5 && Shown < 1)
		{
			Phase = Dice.FRand() < 0.5f ? 0.2f : 0.7f; // One foot passes the other, closest to standing
		}
		Shown = FMath::FInterpTo(Shown, Wanted, Step, Wanted > Shown ? 7 : 9);
		if (Shown < 1.5f && Wanted < 1)
		{
			Shown = 0;
		}
		// Which two clips, and how much of the second
		First = 0;
		Between = 0;
		while (First + 1 < Ways.Num())
		{
			const float Slow = Ways[First]->Speed;
			const float Fast = Ways[First + 1]->Speed;
			const float Middle = FMath::Sqrt(Slow * Fast);
			const float From = FMath::Min(Slow * 1.2f, Middle * 0.95f);
			const float To = FMath::Max(Fast * 0.85f, Middle * 1.05f);
			if (Shown < To)
			{
				Between = FMath::SmoothStep(From, To, Shown);
				break;
			}
			++First;
		}
		// The clock runs so fast that a standing foot moves back exactly as fast as the body moves forward
		const FNeonMove& A = *Ways[First];
		const FNeonMove& B = *Ways[FMath::Min(First + 1, Ways.Num() - 1)];
		const float Stride = FMath::Lerp(A.Speed * GetCycle(A), B.Speed * GetCycle(B), Between) * FMath::Max(GetWalking(), 0.2f);
		const float Natural = 1 / FMath::Lerp(GetCycle(A), GetCycle(B), Between);
		const float Rate = FMath::Clamp(FMath::Max(Wanted, Shown * 0.6f) / Stride, 0.f, Natural * 1.7f);
		Phase = FMath::Frac(Phase + Rate * Step * (Speed < -1 ? -1 : 1) + 1);
	}

	/** Seconds for one double step */
	static float GetCycle(const FNeonMove& Way)
	{
		return Way.Sequence->GetPlayLength() / Way.Cycles;
	}

	/** Share of the walk in the pose. Below the slowest walk the steps get smaller. */
	float GetWalking() const
	{
		return Shown <= 0 ? 0 : FMath::Min(1.f, FMath::Sqrt(Shown / (Ways[0]->Speed * 0.8f)));
	}

	void Sample(const FNeonMove& Move, float Time, FPoseContext& Out, int32 PelvisAt) const
	{
		FAnimationPoseData Data(Out);
		Move.Sequence->GetAnimationPose(Data, FAnimExtractContext(FMath::Min(Time, Move.Sequence->GetPlayLength()), false, {}, false));
		if (PelvisAt != INDEX_NONE)
		{
			// The clips come from a man with his pelvis at 89.5 cm and a woman at 92.3 cm
			FTransform& Hip = Out.Pose[FCompactPoseBoneIndex(PelvisAt)];
			Hip.SetTranslation(Hip.GetTranslation() * (PelvisHeight / (Move.Name.ToString().StartsWith(TEXT("f_")) ? 92.33f : 89.52f)));
		}
	}

	void SampleWalk(FPoseContext& Out, int32 PelvisAt) const
	{
		const FNeonMove& A = *Ways[First];
		Sample(A, Phase / A.Cycles * A.Sequence->GetPlayLength(), Out, PelvisAt);
		if (Between > 0.01f)
		{
			const FNeonMove& B = *Ways[First + 1];
			FPoseContext Faster(Out);
			Sample(B, Phase / B.Cycles * B.Sequence->GetPlayLength(), Faster, PelvisAt);
			Mix(Out.Pose, Faster.Pose, Between);
		}
	}

	static void Mix(FCompactPose& Into, const FCompactPose& From, float Weight)
	{
		for (const FCompactPoseBoneIndex Bone : Into.ForEachBoneIndex())
		{
			Into[Bone].BlendWith(From[Bone], Weight);
		}
	}

	void Mix(FCompactPose& Into, const FCompactPose& From, const FWeights& Weights) const
	{
		const FBoneContainer& Container = Into.GetBoneContainer();
		for (const FCompactPoseBoneIndex Bone : Into.ForEachBoneIndex())
		{
			const float Weight = Weights[Parts[Container.MakeMeshPoseIndex(Bone).GetInt()]];
			if (Weight > 0)
			{
				Into[Bone].BlendWith(From[Bone], FMath::Min(Weight, 1.f));
			}
		}
	}

	/** Place of a bone relative to the component */
	static FTransform InBody(const FCompactPose& Pose, int32 Bone)
	{
		const FBoneContainer& Container = Pose.GetBoneContainer();
		FCompactPoseBoneIndex Index(Bone);
		FTransform Place = Pose[Index];
		for (Index = Container.GetParentBoneIndex(Index); Index.IsValid(); Index = Container.GetParentBoneIndex(Index))
		{
			Place *= Pose[Index];
		}
		return Place;
	}

	static FQuat ParentTurn(const FCompactPose& Pose, int32 Bone)
	{
		const FCompactPoseBoneIndex Parent = Pose.GetBoneContainer().GetParentBoneIndex(FCompactPoseBoneIndex(Bone));
		return Parent.IsValid() ? InBody(Pose, Parent.GetInt()).GetRotation() : FQuat::Identity;
	}

	/** Turns a bone and everything on it. Turn is in the space of the component. */
	static void Rotate(FCompactPose& Pose, int32 Bone, const FQuat& Turn)
	{
		if (Bone != INDEX_NONE)
		{
			const FQuat Parent = ParentTurn(Pose, Bone);
			FTransform& Local = Pose[FCompactPoseBoneIndex(Bone)];
			Local.SetRotation((Parent.Inverse() * Turn * Parent * Local.GetRotation()).GetNormalized());
		}
	}

	/** Bends shoulder and elbow so that the hand is at Target. */
	static void Reach(FCompactPose& Pose, int32 Upper, int32 Fore, int32 Hand, const FVector& Target, const FVector& Elbow, float Weight)
	{
		if (Upper == INDEX_NONE || Fore == INDEX_NONE || Hand == INDEX_NONE || Weight <= 0.01f)
		{
			return;
		}
		const FVector A = InBody(Pose, Upper).GetTranslation();
		const FVector B = InBody(Pose, Fore).GetTranslation();
		const FVector C = InBody(Pose, Hand).GetTranslation();
		const FVector Goal = FMath::Lerp(C, Target, Weight);
		const double UpperLength = FVector::Dist(A, B);
		const double ForeLength = FVector::Dist(B, C);
		const double Far = FMath::Clamp(FVector::Dist(A, Goal), 5.0, UpperLength + ForeLength - 0.5);
		const FVector Way = (Goal - A).GetSafeNormal();
		const FVector Side = FMath::Lerp((B - A).GetSafeNormal(), Elbow, static_cast<double>(Weight));
		const FVector Out = (Side - Way * FVector::DotProduct(Side, Way)).GetSafeNormal();
		const double Cosine = FMath::Clamp((UpperLength * UpperLength + Far * Far - ForeLength * ForeLength) / (2 * UpperLength * Far), -1.0, 1.0);
		const FVector NewB = A + Way * UpperLength * Cosine + Out * UpperLength * FMath::Sqrt(1 - Cosine * Cosine);
		Rotate(Pose, Upper, FQuat::FindBetweenVectors(B - A, NewB - A));
		const FVector Joint = InBody(Pose, Fore).GetTranslation();
		const FVector End = InBody(Pose, Hand).GetTranslation();
		Rotate(Pose, Fore, FQuat::FindBetweenVectors(End - Joint, A + Way * Far - Joint));
	}

	void Finish(FCompactPose& Pose, const int32 (&At)[BoneCount], float Walking, float Holding, const FQuat& HoldTurn, float Driving) const
	{
		if (Walking > 0 && At[Pelvis] != INDEX_NONE)
		{
			// Around the feet: z tips to the side around x and to the front around y
			const FQuat Lean = FQuat(FVector::YAxisVector, LeanFront) * FQuat(FVector::XAxisVector, -LeanSide);
			FTransform& Hip = Pose[FCompactPoseBoneIndex(At[Pelvis])];
			Hip.SetTranslation(Lean.RotateVector(Hip.GetTranslation()));
			Hip.SetRotation(Lean * Hip.GetRotation());
		}
		if (FMath::Abs(ShownLook.X) + FMath::Abs(ShownLook.Y) > 0.5)
		{
			const auto Part = [this](double Share)
			{
				return FQuat(FVector::ZAxisVector, FMath::DegreesToRadians(ShownLook.X * Share)) * FQuat(FVector::YAxisVector, FMath::DegreesToRadians(-ShownLook.Y * Share));
			};
			Rotate(Pose, At[Spine2], Part(0.15));
			Rotate(Pose, At[Neck], Part(0.35));
			Rotate(Pose, At[Head], Part(0.5));
		}
		if (Holding > 0)
		{
			const FQuat Parent = ParentTurn(Pose, At[LeftHandBone]);
			FTransform& Local = Pose[FCompactPoseBoneIndex(At[LeftHandBone])];
			Local.SetRotation(FQuat::Slerp(Local.GetRotation(), Parent.Inverse() * HoldTurn, Holding));
		}
		if (Driving > 0)
		{
			Reach(Pose, At[LeftUpperArm], At[LeftForearm], At[LeftHandBone], LeftHand, FVector(-0.2, -0.6, -0.8), Driving);
			Reach(Pose, At[RightUpperArm], At[RightForearm], At[RightHandBone], RightHand, FVector(-0.2, 0.6, -0.8), Driving);
			const FBoneContainer& Container = Pose.GetBoneContainer();
			for (const TPair<int32, float>& Finger : Grip)
			{
				const FCompactPoseBoneIndex Index = Finger.Key == INDEX_NONE ? FCompactPoseBoneIndex(INDEX_NONE) : Container.MakeCompactPoseIndex(FMeshPoseBoneIndex(Finger.Key));
				if (Index.IsValid())
				{
					FTransform& Local = Pose[Index];
					Local.SetRotation(Local.GetRotation() * FQuat(FVector::YAxisVector, -Finger.Value * Driving));
				}
			}
		}
		if (Blink < 0.16f && At[Head] != INDEX_NONE)
		{
			const float Closed = FMath::Sin(Blink / 0.16f * UE_PI);
			CloseLid(Pose, At[LeftLid], At[LeftEye], Closed);
			CloseLid(Pose, At[RightLid], At[RightEye], Closed);
		}
	}

	/** The upper lid slides down around the middle of the eye. Both hang on the head, whose x axis points up, y to the side and z to the front. */
	static void CloseLid(FCompactPose& Pose, int32 Lid, int32 Eye, float Closed)
	{
		if (Lid != INDEX_NONE && Eye != INDEX_NONE)
		{
			const FVector Middle = Pose[FCompactPoseBoneIndex(Eye)].GetTranslation();
			FTransform& Local = Pose[FCompactPoseBoneIndex(Lid)];
			const FQuat Down(FVector::YAxisVector, -LidAngle * Closed);
			Local.SetTranslation(Middle + Down.RotateVector(Local.GetTranslation() - Middle));
			Local.SetRotation(Down * Local.GetRotation());
		}
	}

	static constexpr float LidAngle = 0.55f;

	const FNeonMoveSet* Moves = nullptr;
	const FNeonMove* Usual = nullptr;
	TArray<const FNeonMove*, TInlineAllocator<8>> Ways;
	/** EPart of every bone of the mesh */
	TArray<uint8> Parts;
	/** Index of every EBone in the mesh */
	TArray<int32> Bones;
	/** Finger bones and how far they bend around a steering wheel */
	TArray<TPair<int32, float>> Grip;
	float PelvisHeight = 90;
	FRandomStream Dice;

	// Copied from the instance before every update
	float Speed = 0;
	float LastSpeed = 0;
	float Turning = 0;
	float LastYaw = 0;
	ENeonPose Posture = ENeonPose::Stand;
	FVector2f Look = FVector2f::ZeroVector;
	FVector LeftHand = FVector::ZeroVector;
	FVector RightHand = FVector::ZeroVector;

	// What runs. The last one is the newest and fades in over the others.
	TArray<FNeonPlaying, TInlineAllocator<4>> Standing;
	FNeonPlaying Once;
	float OnceRate = 1;
	float OnceEnd = 0;
	float PhoneWeight = 0;

	// The walk: speed after smoothing, place in the double step (0 = left foot in front), clips and their mix
	float Shown = 0;
	float Phase = 0;
	int32 First = 0;
	float Between = 0;

	float LeanSide = 0;
	float LeanFront = 0;
	FVector2D ShownLook = FVector2D::ZeroVector;
	float Blink = 2;
};

UNeonAnimInstance::UNeonAnimInstance()
{
	bUseMultiThreadedAnimationUpdate = true;
}

FAnimInstanceProxy* UNeonAnimInstance::CreateAnimInstanceProxy()
{
	return new FNeonAnimProxy(this);
}

void UNeonAnimInstance::SetPerson(bool bNewFemale, FName NewWalk, int32 NewSeed)
{
	bFemale = bNewFemale;
	Walk = NewWalk;
	Seed = NewSeed;
}

void UNeonAnimInstance::SetPose(ENeonPose NewPose)
{
	const bool bPicture = NewPose == ENeonPose::Picture;
	if (bPicture != (Pose == ENeonPose::Picture))
	{
		UNeonLooks::HoldPhone(GetSkelMeshComponent(), bPicture);
	}
	Pose = NewPose;
}

bool UNeonAnimInstance::PlayOnce(FName Move, float Rate)
{
	const UNeonLooks* Looks = UNeonLooks::Get();
	if (!Looks || !Looks->GetMoves(bFemale).Once.Contains(Move))
	{
		return false;
	}
	Once = Move;
	OnceRate = Rate;
	bOnceChanged = true;
	bPlayingOnce = true;
	return true;
}

void UNeonAnimInstance::StopOnce()
{
	Once = NAME_None;
	bOnceChanged = bPlayingOnce;
	bPlayingOnce = false;
}

void UNeonAnimInstance::LookAtPoint(const FVector& Point)
{
	if (const USkeletalMeshComponent* Component = GetSkelMeshComponent())
	{
		const FVector Eyes = Component->GetComponentLocation() + FVector(0, 0, 165 * Component->GetComponentScale().Z);
		const FRotator Way = Component->GetComponentQuat().UnrotateVector(Point - Eyes).Rotation();
		SetLookAt(FMath::Abs(Way.Yaw) < 110 ? Way.Yaw : 0, Way.Pitch);
	}
}
