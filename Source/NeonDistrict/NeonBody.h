#pragma once

#include "Components/SkeletalMeshComponent.h"
#include "CoreMinimal.h"

#include "NeonBody.generated.h"

/** What a body does on top of its animation */
struct FNeonBend
{
	/** 0 to 1: the hips sink and the knees bend, while the feet stay where the animation has them. 1 is squatting. */
	float Squat = 0;
	/** Degrees that the back bends forward. The head keeps looking ahead. */
	float Bow = 0;
	/** 0 to 1: the hands go to this place in the world, for example on top of a rail. */
	float Reach = 0;
	FVector Hands = FVector::ZeroVector;
	/** 0 to 1: how much the pose of a jump replaces the usual animation */
	float Air = 0;
	/** -1 pushing off, 0 the highest point, 1 just before landing */
	float Flight = 0;
	/** 0 jumping on the spot, 1 a long stride */
	float Stride = 0;
	/** Seconds in the air. Whoever falls for long rows with the arms. */
	float AirSeconds = 0;
};

/**
 * The body of the player. There are no animations for sneaking, hopping over rails, landing and rolling, so this bends
 * knees, hips, back and arms after the usual animation has done its part.
 */
UCLASS()
class UNeonBody : public USkeletalMeshComponent
{
	GENERATED_BODY()

public:
	FNeonBend Bend;

	/** Height of the hips above the feet while standing */
	double GetHipHeight() const { return HipHeight; }

	virtual void FinalizeBoneTransform() override;

private:
	void Jump(TArray<FTransform>& Bones);

	/** The foot that was in front when the jump began goes first. */
	bool bLeftLeads = false;
	bool bInJump = false;
	enum EJoint : uint8
	{
		Pelvis,
		Spine,
		Neck,
		LeftThigh,
		LeftCalf,
		LeftFoot,
		RightThigh,
		RightCalf,
		RightFoot,
		LeftUpperArm,
		LeftForearm,
		LeftHand,
		RightUpperArm,
		RightForearm,
		RightHand,
		JointCount
	};

	bool FindJoints();
	void Turn(TArray<FTransform>& Bones, EJoint Joint, const FQuat& By) const;
	/** Bends the two bones above End until it is at Target. The middle joint goes towards Pole. */
	void PutLimb(TArray<FTransform>& Bones, EJoint Upper, EJoint Lower, EJoint End, const FVector& Target, const FVector& Pole) const;

	TWeakObjectPtr<const USkeletalMesh> KnownMesh;
	int32 Joints[JointCount] = {};
	/** For every bone: which joints move it, one bit each */
	TArray<uint32> MovedBy;
	double HipHeight = 90;
	bool bFound = false;
};
