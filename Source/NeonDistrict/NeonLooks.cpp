#include "NeonLooks.h"

#include "Animation/AnimSequence.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/EngineTypes.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "NeonAnimInstance.h"

namespace
{
	/** The walks from slow to fast. A person's own walk replaces the ones with a similar speed. */
	const TCHAR* const Ways[] = { TEXT("walk_slow_01"), TEXT("walk_neutral_01"), TEXT("walk_fast_01"), TEXT("run_slow_01"), TEXT("run_neutral"), TEXT("run_fast_01") };

	/** The loops for each pose. Women without their own version move like men. */
	struct FPoseList
	{
		ENeonPose Pose;
		TArray<const TCHAR*> Names;
	};
	const TArray<FPoseList>& GetPoseLists()
	{
		static const TArray<FPoseList> Lists = {
			{ ENeonPose::Stand, { TEXT("idle_neutral_01"), TEXT("idle_neutral_02"), TEXT("idle_look_around_01"), TEXT("idle_breathe_01") } },
			{ ENeonPose::Wait, { TEXT("idle_waiting_01"), TEXT("idle_look_around_02"), TEXT("idle_shake_leg_01"), TEXT("idle_touch_hair_01") } },
			{ ENeonPose::Phone, { TEXT("cell_phone_textmessage") } },
			{ ENeonPose::Umbrella, { TEXT("umbrella_idle_01"), TEXT("umbrella_idle_02") } },
			{ ENeonPose::Talk, { TEXT("gestic_talk_neutral_01"), TEXT("gestic_talk_excited_01") } },
			{ ENeonPose::Listen, { TEXT("gestic_listen_neutral_01") } },
			{ ENeonPose::Sit, { TEXT("sit_chair_idle_neutral_01") } },
			{ ENeonPose::Crouch, { TEXT("crouch_idle") } },
			{ ENeonPose::Work, { TEXT("work_mid"), TEXT("work_table") } },
			{ ENeonPose::Picture, { TEXT("take_picture") } },
			{ ENeonPose::Dance, { TEXT("dancing_cool") } },
			{ ENeonPose::Laugh, { TEXT("gestic_laugh_low") } },
			{ ENeonPose::Angry, { TEXT("idle_angry_01") } },
		};
		return Lists;
	}

	const TPair<const TCHAR*, const TCHAR*> Gestures[] = {
		{ TEXT("KnockDoor"), TEXT("knock_door") }, { TEXT("Take"), TEXT("documents_take") }, { TEXT("Wave"), TEXT("wave_01") }, { TEXT("Work"), TEXT("work_mid") },
		{ TEXT("Shrug"), TEXT("gestic_shrug_01") }, { TEXT("TryDoor"), TEXT("try_door_inwards") }, { TEXT("Stumble"), TEXT("walk_drunk") } };

	/** Where things are held, in the space of the bone. x points along the hand to the fingers. */
	struct FHold
	{
		const TCHAR* Bone;
		FVector Place;
		/** Where the top and the front of the thing point to. */
		FVector Up;
		FVector Front;
		/** Beyond this distance the thing isn't drawn. In cm. */
		float Reach;
	};

	FHold GetHold(ENeonThing Thing)
	{
		switch (Thing)
		{
		case ENeonThing::Phone:
			return { TEXT("R_Hand"), FVector(7.9, 2.9, 2.35), FVector(-0.17, 0.37, 0.92), FVector(0.75, 0.65, -0.12), 2500 };
		case ENeonThing::ShoppingBag:
			return { TEXT("R_Hand"), FVector(9, 0, 2.6), FVector(-1, 0, 0), FVector(0, 1, 0), 9000 };
		case ENeonThing::CourierBag:
			return { TEXT("Spine2"), FVector(0, 0, 0), FVector(1, 0, 0), FVector(0, 0, 1), 15000 };
		default:
			// Leans over the head a little, because the hand is beside it
			return { TEXT("L_Hand"), FVector(7.4, 0.6, 2.9), FVector(0.22, -0.955, 0.14), FVector(1, 0.2, 0), 16000 };
		}
	}

	/** The phone while taking a picture: sideways, held by both hands. */
	const FHold PictureHold = { TEXT("R_Hand"), FVector(12.5, 5.3, 9.3), FVector(-0.3, 0.94, 0.08), FVector(-0.51, -0.13, -0.82), 2500 };

	// What M_Person reads from the component
	constexpr int32 DryIndex = 0;
	constexpr int32 TintIndex = 1;
	constexpr int32 ScreenIndex = 4;

	const FName ThingTag(TEXT("NeonThing"));
}

UNeonLooks* UNeonLooks::Get()
{
	static UNeonLooks* Looks = nullptr;
	if (!Looks)
	{
		Looks = LoadObject<UNeonLooks>(nullptr, TEXT("/Game/People/DA_Looks.DA_Looks"));
		if (Looks)
		{
			Looks->AddToRoot();
		}
	}
	return Looks;
}

void UNeonLooks::LoadEverybody()
{
	Everybody.Reset();
	for (const FNeonLook& Look : Looks)
	{
		Everybody.Add(Look.Mesh.LoadSynchronous());
	}
}

const FNeonLook* UNeonLooks::Find(FName Look) const
{
	return Looks.FindByPredicate([Look](const FNeonLook& Other) { return Other.Name == Look; });
}

FName UNeonLooks::FindRole(ENeonRole Role, int32 Index) const
{
	TArray<FName> Names;
	for (const FNeonLook& Look : Looks)
	{
		if (Look.Role == Role)
		{
			Names.Add(Look.Name);
		}
	}
	return Names.IsEmpty() ? NAME_None : Names[FMath::Abs(Index) % Names.Num()];
}

FName UNeonLooks::PickCrowd(const FRandomStream& Random) const
{
	float Sum = 0;
	for (const FNeonLook& Look : Looks)
	{
		Sum += Look.Weight;
	}
	float Left = Random.FRand() * Sum;
	for (const FNeonLook& Look : Looks)
	{
		Left -= Look.Weight;
		if (Left < 0 && Look.Weight > 0)
		{
			return Look.Name;
		}
	}
	return Looks.IsEmpty() ? NAME_None : Looks[0].Name;
}

const FNeonMove* UNeonLooks::FindMove(FName Move) const
{
	return Moves.FindByPredicate([Move](const FNeonMove& Other) { return Other.Name == Move && Other.Sequence; });
}

const FNeonMoveSet& UNeonLooks::GetMoves(bool bFemale) const
{
	check(IsInGameThread());
	if (!bSetsReady)
	{
		bSetsReady = true;
		for (int32 Kind = 0; Kind < 2; ++Kind)
		{
			const auto Pick = [this, Kind](const TCHAR* Name) -> const FNeonMove*
			{
				const FNeonMove* Own = FindMove(FName(FString(Kind == 1 ? TEXT("f_") : TEXT("m_")) + Name));
				return Own ? Own : FindMove(FName(FString(TEXT("m_")) + Name));
			};
			FNeonMoveSet& Set = Sets[Kind];
			for (const TCHAR* Name : Ways)
			{
				if (const FNeonMove* Move = Pick(Name))
				{
					Set.Ways.Add(*Move);
				}
			}
			Set.Ways.Sort([](const FNeonMove& A, const FNeonMove& B) { return A.Speed < B.Speed; });
			for (const FPoseList& List : GetPoseLists())
			{
				for (const TCHAR* Name : List.Names)
				{
					if (const FNeonMove* Move = Pick(Name))
					{
						Set.Poses[static_cast<int32>(List.Pose)].Add(*Move);
					}
				}
			}
			for (const TPair<const TCHAR*, const TCHAR*>& Gesture : Gestures)
			{
				if (const FNeonMove* Move = Pick(Gesture.Value))
				{
					Set.Once.Add(Gesture.Key, *Move);
				}
			}
		}
	}
	return Sets[bFemale ? 1 : 0];
}

bool UNeonLooks::Dress(USkeletalMeshComponent* Body, FName LookName, int32 Seed) const
{
	const FNeonLook* Look = Find(LookName);
	USkeletalMesh* Mesh = Look ? Look->Mesh.LoadSynchronous() : nullptr;
	if (!Body || !Mesh)
	{
		return false;
	}
	const bool bHero = Look->Role == ENeonRole::Hero;
	const FRandomStream Dice(Seed * 31 + 7);

	Body->SetSkeletalMesh(Mesh);
	Body->SetAnimInstanceClass(UNeonAnimInstance::StaticClass());
	if (UNeonAnimInstance* Animation = Cast<UNeonAnimInstance>(Body->GetAnimInstance()))
	{
		Animation->SetPerson(Look->bFemale, Look->Walk, Seed);
	}
	Body->SetRelativeScale3D(FVector(Look->Scale * (bHero ? 1 : Dice.FRandRange(0.975f, 1.025f))));

	// Nobody needs the exact shape of a person for collisions. The capsule or box of the owner does that.
	Body->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	Body->SetGenerateOverlapEvents(false);
	Body->SetCanEverAffectNavigation(false);
	if (!bHero)
	{
		Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
		Body->bEnableUpdateRateOptimizations = true;
		Body->bComponentUseFixedSkelBounds = true;
		if (FAnimUpdateRateParameters* Rate = Body->AnimUpdateRateParams)
		{
			// By size on screen: every frame near the camera, every 2nd, 3rd or 4th farther away, with interpolation in between
			Rate->BaseVisibleDistanceFactorThesholds = { 0.22f, 0.11f, 0.06f };
			Rate->BaseNonRenderedUpdateRate = 8;
			Rate->bInterpolateSkippedFrames = true;
		}
	}

	FLinearColor Tint(0, 0, 0);
	if (Look->bRecolor && Seed != 0)
	{
		// Offsets from 1. Mostly dark city colors, sometimes a strong one.
		static const FLinearColor Colors[] = { FLinearColor(0, 0, 0), FLinearColor(-0.65f, -0.6f, -0.5f), FLinearColor(-0.45f, -0.5f, -0.55f), FLinearColor(-0.7f, -0.45f, -0.3f), FLinearColor(0.1f, -0.65f, -0.6f), FLinearColor(-0.6f, -0.3f, -0.45f), FLinearColor(0.15f, 0.05f, -0.45f), FLinearColor(-0.3f, -0.6f, 0) };
		Tint = Colors[Dice.RandHelper(UE_ARRAY_COUNT(Colors))];
	}
	Body->SetCustomPrimitiveDataFloat(DryIndex, 0);
	Body->SetCustomPrimitiveDataVector3(TintIndex, FVector(Tint.R, Tint.G, Tint.B));
	return true;
}

void UNeonLooks::HoldPhone(const USkeletalMeshComponent* Body, bool bPicture)
{
	const UNeonLooks* Looks = Get();
	if (!Body || !Looks)
	{
		return;
	}
	for (USceneComponent* Child : Body->GetAttachChildren())
	{
		UStaticMeshComponent* Part = Cast<UStaticMeshComponent>(Child);
		if (Part && Part->ComponentHasTag(ThingTag) && Part->GetStaticMesh() == Looks->Phone)
		{
			const FHold Hold = bPicture ? PictureHold : GetHold(ENeonThing::Phone);
			Part->SetRelativeLocationAndRotation(Hold.Place, FRotationMatrix::MakeFromZX(Hold.Up, Hold.Front).ToQuat());
		}
	}
}

void UNeonLooks::SetWet(USkeletalMeshComponent* Body, float Wet)
{
	if (Body)
	{
		Body->SetCustomPrimitiveDataFloat(DryIndex, 1 - FMath::Clamp(Wet, 0.f, 1.f));
	}
}

UStaticMeshComponent* UNeonLooks::Give(USkeletalMeshComponent* Body, ENeonThing Thing, int32 Variant) const
{
	if (!Body || !Body->GetOwner())
	{
		return nullptr;
	}
	UStaticMesh* Mesh = nullptr;
	switch (Thing)
	{
	case ENeonThing::Umbrella:
		Mesh = Umbrella;
		break;
	case ENeonThing::ClearUmbrella:
		Mesh = ClearUmbrella;
		break;
	case ENeonThing::Phone:
		Mesh = Phone;
		break;
	case ENeonThing::ShoppingBag:
		Mesh = ShoppingBags.IsEmpty() ? nullptr : ShoppingBags[FMath::Abs(Variant) % ShoppingBags.Num()].Get();
		break;
	case ENeonThing::CourierBag:
		Mesh = CourierBag;
		break;
	default:
		break;
	}
	const UNeonAnimInstance* Animation = Cast<UNeonAnimInstance>(Body->GetAnimInstance());
	const FHold Hold = Thing == ENeonThing::Phone && Animation && Animation->GetPose() == ENeonPose::Picture ? PictureHold : GetHold(Thing);

	// One thing per bone: a phone replaces a shopping bag, but the bag on the back stays
	UStaticMeshComponent* Part = nullptr;
	for (USceneComponent* Child : Body->GetAttachChildren())
	{
		if (Child && Child->ComponentHasTag(ThingTag) && (Thing == ENeonThing::None ? Child->GetAttachSocketName() != TEXT("Spine2") : Child->GetAttachSocketName() == Hold.Bone))
		{
			Part = Cast<UStaticMeshComponent>(Child);
			Part->SetVisibility(Mesh != nullptr);
		}
	}
	if (FCString::Strcmp(Hold.Bone, TEXT("R_Hand")) == 0 || Thing == ENeonThing::None)
	{
		Body->SetCustomPrimitiveDataFloat(ScreenIndex, Thing == ENeonThing::Phone ? 1 : 0);
	}
	if (!Mesh)
	{
		return nullptr;
	}
	if (!Part)
	{
		Part = NewObject<UStaticMeshComponent>(Body->GetOwner());
		Part->ComponentTags.Add(ThingTag);
		Part->SetMobility(EComponentMobility::Movable);
		Part->SetupAttachment(Body, Hold.Bone);
		Part->RegisterComponent();
	}
	Part->EmptyOverrideMaterials();
	Part->SetStaticMesh(Mesh);
	Part->SetRelativeLocationAndRotation(Hold.Place, FRotationMatrix::MakeFromZX(Hold.Up, Hold.Front).ToQuat());
	Part->SetCollisionProfileName(UCollisionProfile::NoCollision_ProfileName);
	Part->SetGenerateOverlapEvents(false);
	Part->SetCanEverAffectNavigation(false);
	Part->SetCullDistance(Hold.Reach);
	Part->SetCastShadow(Thing != ENeonThing::ClearUmbrella && Thing != ENeonThing::Phone);
	if (Thing == ENeonThing::Umbrella && !UmbrellaColors.IsEmpty())
	{
		Part->SetMaterialByName(TEXT("M_Umbrella"), UmbrellaColors[FMath::Abs(Variant) % UmbrellaColors.Num()]);
	}
	if (Thing == ENeonThing::ClearUmbrella && !ClearUmbrellaShafts.IsEmpty())
	{
		Part->SetMaterialByName(TEXT("M_UmbrellaShaft"), ClearUmbrellaShafts[FMath::Abs(Variant) % ClearUmbrellaShafts.Num()]);
	}
	return Part;
}

ANeonFigure::ANeonFigure()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Body = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(RootComponent);
}

void ANeonFigure::BeginPlay()
{
	Super::BeginPlay();
	const UNeonLooks* Looks = UNeonLooks::Get();
	if (!Looks)
	{
		return;
	}
	const FRandomStream Dice(Seed);
	Looks->Dress(Body, Look.IsNone() ? Looks->PickCrowd(Dice) : Look, Seed);
	Looks->Give(Body, Thing, Seed);
	UNeonLooks::SetWet(Body, Wet);
	if (UNeonAnimInstance* Animation = Cast<UNeonAnimInstance>(Body->GetAnimInstance()))
	{
		Animation->SetPose(Pose);
		Animation->SetSpeed(Speed);
	}
	Middle = GetActorLocation();
	// Figures that never change need no tick of their own
	SetActorTickEnabled(Circle > 0 || !Gesture.IsNone());
}

void ANeonFigure::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UNeonAnimInstance* Animation = Cast<UNeonAnimInstance>(Body->GetAnimInstance());
	if (!Animation)
	{
		return;
	}
	if (Circle > 0)
	{
		Angle += Speed / Circle * DeltaSeconds;
		SetActorLocationAndRotation(Middle + FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0) * Circle, FRotator(0, FMath::RadiansToDegrees(Angle) + 90, 0));
	}
	UntilGesture -= DeltaSeconds;
	if (!Gesture.IsNone() && UntilGesture < 0 && !Animation->IsPlayingOnce())
	{
		Animation->PlayOnce(Gesture);
		UntilGesture = 1;
	}
}
