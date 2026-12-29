#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "GameFramework/Actor.h"
#include "NeonAnimInstance.h"

#include "NeonLooks.generated.h"

class UAnimSequence;
class UMaterialInterface;
class USkeletalMesh;
class USkeletalMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;

/** What somebody is in the game. */
UENUM(BlueprintType)
enum class ENeonRole : uint8
{
	Crowd,
	Hero,
	Contact,
	Police,
	Guard,
	Worker
};

/** Things that people carry. */
UENUM(BlueprintType)
enum class ENeonThing : uint8
{
	None,
	/** Cloth, the cheapest one. */
	Umbrella,
	/** See-through vinyl. For one in three people at most. */
	ClearUmbrella,
	Phone,
	ShoppingBag,
	/** On the hero's back. */
	CourierBag
};

/** One person. */
USTRUCT(BlueprintType)
struct FNeonLook
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Look")
	FName Name;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Look")
	TSoftObjectPtr<USkeletalMesh> Mesh;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Look")
	ENeonRole Role = ENeonRole::Crowd;

	/** Moves like a woman. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Look")
	bool bFemale = false;

	/** The usual walk of this person, for example m_walk_cool_01. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Look")
	FName Walk;

	/** How often this person shows up in a crowd. 0 never. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Look")
	float Weight = 1;

	/** Body height compared to the model, so that not everybody is equally tall. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Look")
	float Scale = 1;

	/** Clothes may get another color, which turns one person of a crowd into several. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Look")
	bool bRecolor = false;
};

/** One animation with the numbers measured from it. */
USTRUCT(BlueprintType)
struct FNeonMove
{
	GENERATED_BODY()

	/** Starts with m_ or f_. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Move")
	FName Name;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Move")
	TObjectPtr<UAnimSequence> Sequence;

	/** Of a walk, in cm per second for a person of normal height. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Move")
	float Speed = 0;

	/** Double steps in one loop of a walk. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Move")
	float Cycles = 1;
};

/** The moves of one kind of person, sorted for the animation. Built once from the list of moves. */
struct FNeonMoveSet
{
	/** From slow walk to sprint. */
	TArray<FNeonMove> Ways;

	/** For each ENeonPose, one or more loops that can follow each other. */
	TArray<FNeonMove> Poses[static_cast<int32>(ENeonPose::Count)];

	/** Single gestures. */
	TMap<FName, FNeonMove> Once;
};

/**
 * The cast: who there is, how they move and what they carry. The asset is /Game/People/DA_Looks, made by Tools/unreal/people.py.
 *
 *   const UNeonLooks* Looks = UNeonLooks::Get();
 *   Looks->Dress(Body, Looks->PickCrowd(Random), Seed);
 *   Looks->Give(Body, ENeonThing::Umbrella, Seed);
 */
UCLASS(BlueprintType)
class UNeonLooks : public UDataAsset
{
	GENERATED_BODY()

public:
	/** Stays loaded until the game ends. Null only if the asset is missing. */
	UFUNCTION(BlueprintPure, Category = "Neon")
	static UNeonLooks* Get();

	/** Loads everybody, which takes a moment. Without it, the first person of each look makes the game stutter. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	void LoadEverybody();

	const FNeonLook* Find(FName Look) const;

	/** The first look with this role, for example the hero. */
	FName FindRole(ENeonRole Role, int32 Index = 0) const;

	FName PickCrowd(const FRandomStream& Random) const;

	/**
	 * Gives a component the mesh, the animation, the right height and settings that keep it cheap.
	 * The mesh stands with its feet at the component's origin and looks along its x axis, so it needs no offset besides the height of a capsule.
	 * Seed makes two people with the same look different: clothes, height and rhythm.
	 */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	bool Dress(USkeletalMeshComponent* Body, FName Look, int32 Seed = 0) const;

	/** Puts a thing into the right place on the body, in place of the thing it carried before. Variant picks a color. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	UStaticMeshComponent* Give(USkeletalMeshComponent* Body, ENeonThing Thing, int32 Variant = 0) const;

	/** Moves the phone in somebody's hand to where the pose needs it: low for reading, upright in front of the eyes for a picture. SetPose does that. */
	static void HoldPhone(const USkeletalMeshComponent* Body, bool bPicture);

	/** People under a roof or an umbrella aren't wet. 0 dry, 1 out in the rain. */
	UFUNCTION(BlueprintCallable, Category = "Neon")
	static void SetWet(USkeletalMeshComponent* Body, float Wet);

	const FNeonMove* FindMove(FName Move) const;
	const FNeonMoveSet& GetMoves(bool bFemale) const;

	UPROPERTY(EditAnywhere, Category = "People")
	TArray<FNeonLook> Looks;

	UPROPERTY(EditAnywhere, Category = "People")
	TArray<FNeonMove> Moves;

	/** Colors for cloth umbrellas: materials for the slot M_Umbrella. */
	UPROPERTY(EditAnywhere, Category = "Things")
	TArray<TObjectPtr<UMaterialInterface>> UmbrellaColors;

	/** The shaft of a see-through umbrella can glow: materials for the slot M_UmbrellaShaft. */
	UPROPERTY(EditAnywhere, Category = "Things")
	TArray<TObjectPtr<UMaterialInterface>> ClearUmbrellaShafts;

	UPROPERTY(EditAnywhere, Category = "Things")
	TObjectPtr<UStaticMesh> Umbrella;

	UPROPERTY(EditAnywhere, Category = "Things")
	TObjectPtr<UStaticMesh> ClearUmbrella;

	UPROPERTY(EditAnywhere, Category = "Things")
	TObjectPtr<UStaticMesh> Phone;

	UPROPERTY(EditAnywhere, Category = "Things")
	TArray<TObjectPtr<UStaticMesh>> ShoppingBags;

	UPROPERTY(EditAnywhere, Category = "Things")
	TObjectPtr<UStaticMesh> CourierBag;

private:
	/** Keeps the meshes in memory. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<USkeletalMesh>> Everybody;

	/** Men, women */
	mutable FNeonMoveSet Sets[2];
	mutable bool bSetsReady = false;
};

/** Somebody who stays in one place: a shopkeeper, a guard, people who wait. Also used to look at the cast in the lab. */
UCLASS()
class ANeonFigure : public AActor
{
	GENERATED_BODY()

public:
	ANeonFigure();

	/** Empty picks a random person from the crowd. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	FName Look;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	ENeonPose Pose = ENeonPose::Stand;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	ENeonThing Thing = ENeonThing::None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	int32 Seed = 0;

	/** Walks on the spot, in cm per second. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	float Speed = 0;

	/** Walks in a circle with this radius in cm instead of on the spot. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	float Circle = 0;

	/** A gesture that repeats every few seconds. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	FName Gesture;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Neon")
	float Wet = 1;

	UPROPERTY(VisibleAnywhere, Category = "Neon")
	TObjectPtr<USkeletalMeshComponent> Body;

	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void BeginPlay() override;

private:
	FVector Middle = FVector::ZeroVector;
	float Angle = 0;
	float UntilGesture = 1;
};
