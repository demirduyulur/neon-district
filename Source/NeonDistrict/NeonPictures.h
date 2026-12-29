#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "NeonPictures.generated.h"

class UCameraComponent;

/**
 * Takes pictures from places listed in a file, then quits. Tools/view.sh uses it to look at the city without a window:
 * -NeonViews=/path/views.txt -NeonViewsOut=/path/folder
 * Every line of the file is one picture: name x y z pitch yaw [field of view], in cm and degrees.
 */
UCLASS()
class ANeonPictures : public AActor
{
	GENERATED_BODY()

public:
	ANeonPictures();
	virtual void Tick(float DeltaSeconds) override;

	/** True if the command line asks for pictures. */
	static bool IsWanted();

protected:
	virtual void BeginPlay() override;

private:
	struct FView
	{
		FString Name;
		FVector Location;
		FRotator Rotation;
		float FieldOfView;
	};

	void ShowView();
	void RunCommands();
	void Done();

	UPROPERTY()
	TObjectPtr<UCameraComponent> Camera;

	TArray<FView> Views;
	FString Folder;
	int32 Index = 0;
	int32 FramesShown = 0;
	int32 FramesToWait = 60;
	bool bReady = false;
};
