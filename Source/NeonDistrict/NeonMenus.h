#pragma once

#include "CoreMinimal.h"
#include "NeonInterface.h"
#include "NeonMinimap.h"
#include "NeonMissions.h"
#include "Widgets/SLeafWidget.h"

class FNeonPainter;
struct FKey;

/** One line in a menu that the player can choose. */
struct FNeonItem
{
	FString Label;
	/** A small Japanese word beside the label while it's chosen */
	FString Japanese;
	FString Help;
	bool bEnabled = true;
	/** Enter, the A button or a click */
	TFunction<void()> Do;

	/** For sliders: 0 to 1 */
	TFunction<float()> Get;
	TFunction<void(float)> Set;
	float Step = 0.05f;
	/** What stands behind the slider, for example "80" */
	TFunction<FString()> Show;
	/** For switches. Do turns them around. */
	TFunction<bool()> IsOn;

	/** A little space and a headline above this line */
	FString Group;
	TOptional<FNeonMissionInfo> Mission;

	/** 0 to 1 while it's chosen, moves softly */
	float Lit = 0;
};

/** All menus. It covers the screen while one is open and paints everything itself, so mouse, keys and controller work the same way everywhere. */
class SNeonMenu : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SNeonMenu) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& Arguments, UNeonInterface* NewOwner);

	/** Shows another menu. bNew: it was just opened, otherwise the player comes back to it. */
	void Show(ENeonMenu NewMenu, bool bNew);

	// Keys and sticks come from the input processor in NeonInterface.cpp, because they have to work without Slate's focus.
	void PressKey(const FKey& Key, bool bRepeat);
	void ReleaseKey(const FKey& Key);
	void MoveStick(const FKey& Axis, float Value);
	void ForgetKeys();

	/** How strongly the game behind the menu gets blurred. */
	float GetBlur() const;

	virtual void Tick(const FGeometry& Geometry, const double SlateSeconds, const float SlateDelta) override;
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle& Style, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920, 1080); }
	virtual FReply OnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FReply OnMouseButtonDoubleClick(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FReply OnMouseButtonUp(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FReply OnMouseWheel(const FGeometry& Geometry, const FPointerEvent& Event) override;
	virtual FCursorReply OnCursorQuery(const FGeometry& Geometry, const FPointerEvent& Event) const override;

private:
	// What the menus consist of
	void Build();
	FNeonItem& Add(const FString& Label, const FString& Japanese, TFunction<void()> Do);
	void AddSlider(const FString& Label, const FString& Help, float* Value, float From, float To, float Step, TFunction<FString()> ShowValue);
	void AddSwitch(const FString& Label, const FString& Help, bool* Value);
	void BuildTitle();
	void BuildPause();
	void BuildSettings();
	void BuildMissions();
	void BuildMap();
	void BuildFailed();
	/** A question with two answers instead of the lines of the menu. */
	void Ask(const FString& NewQuestion, const FString& Yes, TFunction<void()> DoIt);
	void SettingsChanged();

	// Choosing
	void Choose(int32 Index, bool bSound = true);
	void Step(int32 Direction);
	void Change(int32 Direction);
	void Accept();
	void GoBack();

	// The large map
	void OpenMap();
	void UpdateMap(float Delta);
	void PlaceWaypoint(const FVector2D& Place);
	void Zoom(float Steps, const FVector2f& Around);

	// Painting
	void PaintBack(FNeonPainter& Painter) const;
	void PaintHeader(FNeonPainter& Painter, float X, float Y, const FString& Words, const FString& Japanese) const;
	void PaintItems(FNeonPainter& Painter, float X, float Y, float Wide, float Row, float Size) const;
	void PaintSettings(FNeonPainter& Painter) const;
	void PaintMissions(FNeonPainter& Painter) const;
	void PaintLogo(FNeonPainter& Painter, float X, float Y, float Wide) const;
	void PaintTitle(FNeonPainter& Painter) const;
	void PaintPause(FNeonPainter& Painter) const;
	void PaintMap(FNeonPainter& Painter) const;
	void PaintFailed(FNeonPainter& Painter) const;
	void PaintCredits(FNeonPainter& Painter) const;
	void PaintHints(FNeonPainter& Painter) const;
	/** The delivery note at the right: what the player has done so far. */
	void PaintSlip(FNeonPainter& Painter, float X, float Y, float Wide) const;

	FVector2f ToUnits(const FGeometry& Geometry, const FPointerEvent& Event) const;
	/** The line under a point, or -1. */
	int32 FindItem(const FVector2f& At) const;

	TWeakObjectPtr<UNeonInterface> Owner;
	ENeonMenu Menu = ENeonMenu::None;
	TArray<FNeonItem> Items;
	int32 Chosen = 0;
	/** Where the player was in each menu */
	TMap<ENeonMenu, int32> Remembered;
	FString Question;
	double Opened = 0;
	double Now = 0;
	bool bMouse = false;

	/** Where the lines are on the screen, filled in while painting */
	mutable TArray<FBox2f> Boxes;
	/** Where the sliders are, the same way */
	mutable TArray<FBox2f> Tracks;
	int32 Dragged = INDEX_NONE;

	TSet<FKey> KeysDown;
	FVector2f LeftStick = FVector2f::ZeroVector;
	FVector2f RightStick = FVector2f::ZeroVector;
	float Triggers = 0;
	int32 StickStep = 0;
	double NextStickStep = 0;

	// The large map
	FNeonMapView View;
	FVector2D WantedAt = FVector2D::ZeroVector;
	float WantedScale = 0.02f;
	float Width = 1920;
	FVector2f Mouse = FVector2f::ZeroVector;
	FVector2f DragStart = FVector2f::ZeroVector;
	FVector2D DragAt = FVector2D::ZeroVector;
	bool bDraggingMap = false;
	bool bDragMoved = false;

	// Credits
	float Scroll = 0;
	mutable float CreditsEnd = 100000;
	double CreditsOver = 0;
};
