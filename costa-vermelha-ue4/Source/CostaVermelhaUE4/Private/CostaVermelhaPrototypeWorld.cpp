#include "CostaVermelhaPrototypeWorld.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/InputComponent.h"
#include "Engine/DirectionalLight.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Engine/PointLight.h"
#include "EngineUtils.h"
#include "InputCoreTypes.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

ACostaVermelhaPrototypeWorld::ACostaVermelhaPrototypeWorld()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickInterval = 0.25f;
    DayNightElapsed = 0.0f;
    PrototypeSun = nullptr;
    bBlockoutBuilt = false;
    bScalingParkComponents = false;
    bInteriorCutawayActive = false;
    SelectedInteriorBuildingId = INDEX_NONE;
    SelectedInteriorFloor = 1;

    static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeAsset(TEXT("/Engine/BasicShapes/Cube.Cube"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderAsset(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereAsset(TEXT("/Engine/BasicShapes/Sphere.Sphere"));

    CubeMesh = CubeAsset.Succeeded() ? CubeAsset.Object : nullptr;
    CylinderMesh = CylinderAsset.Succeeded() ? CylinderAsset.Object : nullptr;
    SphereMesh = SphereAsset.Succeeded() ? SphereAsset.Object : nullptr;
    if (!CubeMesh || !CylinderMesh || !SphereMesh)
    {
        UE_LOG(LogTemp, Warning, TEXT("Costa Vermelha: one or more Engine BasicShapes are unavailable; some blockout primitives will be omitted."));
    }

    SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
    // Static world meshes attach to a static root; otherwise UE may promote them to Movable.
    SceneRoot->SetMobility(EComponentMobility::Static);
    RootComponent = SceneRoot;

}

void ACostaVermelhaPrototypeWorld::BeginPlay()
{
    Super::BeginPlay();
    // Start in a readable dawn instead of making the user wait through the full night on first Play.
    DayNightElapsed = 4.5f;
    if (!bBlockoutBuilt)
    {
        BuildBlockout();
        int32 QueryCollisionParts = 0;
        int32 VisualOnlyParts = 0;
        for (UStaticMeshComponent* Part : BlockoutParts)
        {
            if (!Part)
            {
                continue;
            }
            if (Part->GetCollisionEnabled() == ECollisionEnabled::QueryOnly)
            {
                ++QueryCollisionParts;
            }
            else if (Part->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
            {
                ++VisualOnlyParts;
            }
        }
        if (BlockoutParts.Num() == 0)
        {
            UE_LOG(LogTemp, Error, TEXT("Costa Vermelha: blockout build produced zero components."));
        }
        else
        {
            UE_LOG(LogTemp, Display, TEXT("Costa Vermelha: blockout generated %d components (%d query-collision, %d visual-only)."),
                BlockoutParts.Num(), QueryCollisionParts, VisualOnlyParts);
        }
        bBlockoutBuilt = true;
    }
    AvailableInteriorBuildingIds.Reset();
    for (int32 RoomIndex = 0; RoomIndex < InteriorRoomBuildingIds.Num(); ++RoomIndex)
    {
        AvailableInteriorBuildingIds.AddUnique(InteriorRoomBuildingIds[RoomIndex]);
    }
    AvailableInteriorBuildingIds.Sort();
    if (AvailableInteriorBuildingIds.Num() > 0)
    {
        SelectedInteriorBuildingId = AvailableInteriorBuildingIds[0];
        SelectFirstInteriorFloor();
    }
    BindInteriorCutawayInput();
    for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It) { PrototypeSun = *It; break; }
    UpdateDayNight(0.0f);
}

void ACostaVermelhaPrototypeWorld::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!InputComponent)
    {
        BindInteriorCutawayInput();
    }
    UpdateDayNight(DeltaSeconds);
}

APointLight* ACostaVermelhaPrototypeWorld::AddNightLight(const TCHAR* Name, const FVector& Location, float Intensity, float Radius)
{
    if (!GetWorld()) return nullptr;
    FActorSpawnParameters Params;
    Params.Name = FName(Name);
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    APointLight* Light = GetWorld()->SpawnActor<APointLight>(APointLight::StaticClass(), FTransform(FRotator::ZeroRotator, Location), Params);
    if (!Light) return nullptr;
    UPointLightComponent* Component = Cast<UPointLightComponent>(Light->GetLightComponent());
    if (!Component) { Light->Destroy(); return nullptr; }
    Component->SetMobility(EComponentMobility::Movable);
    Component->SetIntensity(Intensity);
    Component->SetAttenuationRadius(Radius);
    Component->SetLightColor(FLinearColor(1.0f, 0.78f, 0.48f));
    Component->SetCastShadows(false);
    Component->SetVisibility(false);
    NightLights.Add(Light);
    NightLightBaseIntensities.Add(Intensity);
    return Light;
}

void ACostaVermelhaPrototypeWorld::UpdateDayNight(float DeltaSeconds)
{
    if (DeltaSeconds > 0.0f) DayNightElapsed += DeltaSeconds;
    // One complete morning -> afternoon -> night loop takes 90 seconds (30 seconds per phase).
    const float Phase = FMath::Fmod(DayNightElapsed, 90.0f) / 90.0f;
    const float SunHeight = FMath::Sin(Phase * 2.0f * PI);
    const float DawnAlpha = FMath::Clamp(Phase / (8.0f / 90.0f), 0.0f, 1.0f);
    const float DuskAlpha = FMath::Clamp(((72.0f / 90.0f) - Phase) / (18.0f / 90.0f), 0.0f, 1.0f);
    const float SmoothDawn = DawnAlpha * DawnAlpha * (3.0f - 2.0f * DawnAlpha);
    const float SmoothDusk = DuskAlpha * DuskAlpha * (3.0f - 2.0f * DuskAlpha);
    const float DayAmount = Phase < (8.0f / 90.0f) ? SmoothDawn : Phase < (54.0f / 90.0f) ? 1.0f : Phase < (72.0f / 90.0f) ? SmoothDusk : 0.0f;
    const float NightAmount = 1.0f - DayAmount;
    const float HorizonWarmth = FMath::Clamp(1.0f - FMath::Abs(SunHeight) * 2.0f, 0.0f, 1.0f) * NightAmount * (Phase < (8.0f / 90.0f) || (Phase >= (54.0f / 90.0f) && Phase < (72.0f / 90.0f)) ? 1.0f : 0.0f);
    if (PrototypeSun)
    {
        // The sun actually travels across the sky; color warms near sunrise and sunset.
        PrototypeSun->SetActorRotation(FRotator(-10.0f - SunHeight * 55.0f, Phase * 360.0f - 90.0f, 0.0f));
        if (UDirectionalLightComponent* Sun = Cast<UDirectionalLightComponent>(PrototypeSun->GetLightComponent()))
        {
            Sun->SetIntensity(80000.0f * DayAmount);
            const FLinearColor WarmSun(1.0f, 0.61f, 0.35f);
            const FLinearColor ClearDay(1.0f, 0.91f, 0.78f);
            const FLinearColor DayTint = FLinearColor::LerpUsingHSV(ClearDay, WarmSun, HorizonWarmth * 0.72f);
            Sun->SetLightColor(FLinearColor::LerpUsingHSV(FLinearColor(0.12f, 0.18f, 0.34f), DayTint, DayAmount));
        }
    }
    for (int32 LightIndex = 0; LightIndex < NightLights.Num(); ++LightIndex)
    {
        APointLight* Light = NightLights[LightIndex];
        if (!Light) continue;
        if (UPointLightComponent* Component = Cast<UPointLightComponent>(Light->GetLightComponent()))
        {
            const float BaseIntensity = NightLightBaseIntensities.IsValidIndex(LightIndex) ? NightLightBaseIntensities[LightIndex] : 4200.0f;
            Component->SetIntensity(BaseIntensity * NightAmount);
            Component->SetVisibility(NightAmount > 0.03f);
        }
    }
}

UStaticMeshComponent* ACostaVermelhaPrototypeWorld::AddPrimitive(UStaticMesh* Mesh, const TCHAR* Name,
    const FVector& Location, const FVector& Scale, const FLinearColor& Tint,
    bool bEnableCollision, const FRotator& Rotation)
{
    if (!Mesh || !GetRootComponent())
    {
        return nullptr;
    }

    UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(this, FName(Name));
    if (!Part)
    {
        return nullptr;
    }

    Part->SetupAttachment(RootComponent);
    AddInstanceComponent(Part);
    Part->SetStaticMesh(Mesh);

    // Enlarge the city across the horizontal/depth axes; keep vertical scale and light transform unchanged.
    // Keeping this at primitive placement also leaves the directional light transform untouched.
    const float MapHorizontalScale = 3.2f;
    const float MapDepthScale = 5.0f;
    FVector ExpandedLocation = Location;
    ExpandedLocation.X *= MapHorizontalScale;
    ExpandedLocation.Y *= MapDepthScale;
    FVector ExpandedScale = Scale;
    ExpandedScale.X *= MapHorizontalScale;
    ExpandedScale.Y *= MapDepthScale;
    // Apply the amusement-park transform before registration, because these components are Static.
    if (bScalingParkComponents)
    {
        const float ParkScale = 1.7f;
        const FVector ParkCenter(0.0f, 6500.0f * MapDepthScale, 0.0f);
        ExpandedLocation = ParkCenter + (ExpandedLocation - ParkCenter) * ParkScale;
        ExpandedScale *= ParkScale;
    }
    Part->SetRelativeLocation(ExpandedLocation);
    Part->SetRelativeRotation(Rotation);
    Part->SetRelativeScale3D(ExpandedScale);
    // City pieces are positioned before registration and never animate; static mobility avoids
    // treating thousands of fixed blockout meshes as per-frame movable scene components.
    Part->SetMobility(EComponentMobility::Static);
    // Preserve sweep/trace collision for the character, but do not create physics-simulation bodies for fixed scenery.
    // Give blocking scenery an explicit all-channel query profile instead of relying on the component default.
    if (bEnableCollision)
    {
        Part->SetCollisionProfileName(TEXT("BlockAll"));
    }
    Part->SetCollisionEnabled(bEnableCollision ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
    Part->SetGenerateOverlapEvents(false);
    // This prototype has no AI/navigation gameplay; keep decorative blockout out of navmesh builds.
    Part->SetCanEverAffectNavigation(false);
    // Thousands of primitive blockout pieces with dynamic shadows cause heavy render-thread/GPU cost.
    // Keep direct lighting and material colors, but render static scenery without shadow maps.
    Part->SetCastShadow(false);
    Part->RegisterComponent();

    // BasicShapeMaterial in UE4's primitive assets exposes a Color vector parameter.
    // If a particular engine installation uses a different material, the shape still renders.
    UMaterialInstanceDynamic* Material = Part->CreateAndSetMaterialInstanceDynamic(0);
    if (Material)
    {
        Material->SetVectorParameterValue(TEXT("Color"), Tint);
        Material->SetVectorParameterValue(TEXT("BaseColor"), Tint);
        Material->SetScalarParameterValue(TEXT("Roughness"), 0.82f);
    }

    BlockoutParts.Add(Part);
    const FString ComponentName(Name);
    const bool bIsRoomComponent = ComponentName.StartsWith(TEXT("Interior"));
    if (bIsRoomComponent)
    {
        InteriorRoomParts.Add(Part);
        TArray<FString> NameParts;
        ComponentName.ParseIntoArray(NameParts, TEXT("_"), true);
        if (NameParts.Num() >= 3)
        {
            InteriorRoomBuildingIds.Add(FCString::Atoi(*NameParts[1]));
            InteriorRoomFloorIds.Add(FCString::Atoi(*NameParts[2]));
        }
        else
        {
            InteriorRoomBuildingIds.Add(INDEX_NONE);
            InteriorRoomFloorIds.Add(INDEX_NONE);
        }
        Part->SetVisibility(false, false);
        Part->SetHiddenInGame(true, false);
    }
    // Register only opaque body slabs and principal roof slabs. Keep windows, cornices,
    // pilasters, signs, door frames and other facade detail visible during interior inspection.
    const bool bIsBuildingShell = ComponentName.StartsWith(TEXT("ResidentialHouse_")) ||
        ComponentName.StartsWith(TEXT("ResidentialRoof_")) ||
        ComponentName.StartsWith(TEXT("MansionMain_")) ||
        ComponentName.StartsWith(TEXT("MansionWingL_")) ||
        ComponentName.StartsWith(TEXT("MansionTower_")) ||
        ComponentName.StartsWith(TEXT("MansionUpperFloor_")) ||
        ComponentName.StartsWith(TEXT("MansionRoof_")) ||
        ComponentName.StartsWith(TEXT("MansionWingRoof_")) ||
        ComponentName.StartsWith(TEXT("MansionTowerRoof_")) ||
        ComponentName.StartsWith(TEXT("GiantTower_")) ||
        ComponentName.StartsWith(TEXT("TowerCrown_")) ||
        ComponentName.StartsWith(TEXT("AdditionalMidRise_")) ||
        ComponentName.StartsWith(TEXT("MidRiseRoof_")) ||
        ComponentName.StartsWith(TEXT("EastNeighborhoodBuilding_")) ||
        ComponentName.StartsWith(TEXT("EastNeighborhoodRoof_")) ||
        ComponentName.StartsWith(TEXT("BlockoutBuilding_")) ||
        ComponentName.StartsWith(TEXT("ParkTicketBooth_")) ||
        ComponentName.StartsWith(TEXT("ParkServiceRoof_")) ||
        ComponentName.StartsWith(TEXT("ParkServiceBody_")) ||
        ComponentName.Equals(TEXT("KidsPlayground")) || ComponentName.Equals(TEXT("HauntedHouse")) ||
        ComponentName.Equals(TEXT("ParkSnackBar")) || ComponentName.Equals(TEXT("ParkFoodCourt")) ||
        ComponentName.Equals(TEXT("ParkIceCreamShop")) || ComponentName.Equals(TEXT("ParkArcade")) ||
        ComponentName.Equals(TEXT("ParkSouvenirShop")) || ComponentName.Equals(TEXT("ParkRestrooms")) ||
        ComponentName.Equals(TEXT("ParkFirstAid")) || ComponentName.Equals(TEXT("ParkSecurityLostAndFound")) ||
        ComponentName.Equals(TEXT("ParkMaintenanceStorage")) || ComponentName.Equals(TEXT("ParkFamilyRestArea")) ||
        ComponentName.Equals(TEXT("ParkStrollerLockers")) || ComponentName.Equals(TEXT("ParkAccessibilityInfo"));
    if (bIsBuildingShell)
    {
        CutawayShellParts.Add(Part);
        int32 BuildingId = INDEX_NONE;
        if (ComponentName.StartsWith(TEXT("ResidentialHouse_")) || ComponentName.StartsWith(TEXT("ResidentialRoof_")))
        {
            BuildingId = 2000 + FCString::Atoi(*ComponentName.RightChop(ComponentName.Find(TEXT("_"), ESearchCase::IgnoreCase, ESearchDir::FromEnd) + 1)) - 1;
        }
        else if (ComponentName.StartsWith(TEXT("Mansion")))
        {
            const int32 Underscore = ComponentName.Find(TEXT("_"), ESearchCase::IgnoreCase, ESearchDir::FromEnd);
            const int32 MansionBaseId = 1000 + (FCString::Atoi(*ComponentName.Mid(Underscore + 1)) - 1) * 10;
            if (ComponentName.StartsWith(TEXT("MansionWingL_")) || ComponentName.StartsWith(TEXT("MansionWingRoof_")))
                BuildingId = MansionBaseId + 1;
            else if (ComponentName.StartsWith(TEXT("MansionTower_")) || ComponentName.StartsWith(TEXT("MansionTowerRoof_")))
                BuildingId = MansionBaseId + 2;
            else
                BuildingId = MansionBaseId;
        }
        else if (ComponentName.StartsWith(TEXT("GiantTower_")))
        {
            BuildingId = 4000 + FCString::Atoi(*ComponentName.RightChop(11)) - 1;
        }
        else if (ComponentName.StartsWith(TEXT("AdditionalMidRise_")) || ComponentName.StartsWith(TEXT("MidRiseRoof_")))
        {
            const int32 NumberStart = ComponentName.Find(TEXT("_"), ESearchCase::IgnoreCase, ESearchDir::FromEnd) + 1;
            BuildingId = 3000 + FCString::Atoi(*ComponentName.Mid(NumberStart)) - 1;
        }
        else if (ComponentName.StartsWith(TEXT("EastNeighborhoodBuilding_")) || ComponentName.StartsWith(TEXT("EastNeighborhoodRoof_")))
        {
            const int32 NumberStart = ComponentName.Find(TEXT("_"), ESearchCase::IgnoreCase, ESearchDir::FromEnd) + 1;
            BuildingId = 5000 + FCString::Atoi(*ComponentName.Mid(NumberStart)) - 1;
        }
        else if (ComponentName.StartsWith(TEXT("TowerCrown_")))
        {
            const int32 NumberStart = ComponentName.Find(TEXT("_"), ESearchCase::IgnoreCase, ESearchDir::FromEnd) + 1;
            BuildingId = 4000 + FCString::Atoi(*ComponentName.Mid(NumberStart)) - 1;
        }
        else if (ComponentName.StartsWith(TEXT("BlockoutBuilding_")))
        {
            BuildingId = 100 + FCString::Atoi(*ComponentName.RightChop(17)) - 1;
        }
        else if (ComponentName.StartsWith(TEXT("ParkTicketBooth_")))
        {
            BuildingId = 7000 + FCString::Atoi(*ComponentName.RightChop(16)) - 1;
        }
        else if (ComponentName.StartsWith(TEXT("ParkServiceBody_")) || ComponentName.StartsWith(TEXT("ParkServiceRoof_")))
        {
            BuildingId = 6000 + FCString::Atoi(*ComponentName.RightChop(16));
        }
        else if (ComponentName.Equals(TEXT("KidsPlayground"))) BuildingId = 8001;
        else if (ComponentName.Equals(TEXT("HauntedHouse"))) BuildingId = 8002;
        else
        {
            const int32 ServiceId = ComponentName == TEXT("ParkSnackBar") ? 6000 :
                ComponentName == TEXT("ParkFoodCourt") ? 6001 : ComponentName == TEXT("ParkIceCreamShop") ? 6002 :
                ComponentName == TEXT("ParkArcade") ? 6003 : ComponentName == TEXT("ParkSouvenirShop") ? 6004 :
                ComponentName == TEXT("ParkRestrooms") ? 6005 : ComponentName == TEXT("ParkFirstAid") ? 6006 :
                ComponentName == TEXT("ParkSecurityLostAndFound") ? 6007 : ComponentName == TEXT("ParkMaintenanceStorage") ? 6008 :
                ComponentName == TEXT("ParkFamilyRestArea") ? 6009 : ComponentName == TEXT("ParkStrollerLockers") ? 6010 :
                ComponentName == TEXT("ParkAccessibilityInfo") ? 6011 : INDEX_NONE;
            BuildingId = ServiceId;
        }
        CutawayShellBuildingIds.Add(BuildingId);
    }
    return Part;
}

void ACostaVermelhaPrototypeWorld::BindInteriorCutawayInput()
{
    APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
    if (!PC) return;
    EnableInput(PC);
    if (!InputComponent) return;
    InputComponent->BindKey(EKeys::I, IE_Pressed, this, &ACostaVermelhaPrototypeWorld::ToggleInteriorCutaway);
    InputComponent->BindKey(EKeys::N, IE_Pressed, this, &ACostaVermelhaPrototypeWorld::NextInteriorBuilding);
    InputComponent->BindKey(EKeys::LeftBracket, IE_Pressed, this, &ACostaVermelhaPrototypeWorld::PreviousInteriorFloor);
    InputComponent->BindKey(EKeys::RightBracket, IE_Pressed, this, &ACostaVermelhaPrototypeWorld::NextInteriorFloor);
}

void ACostaVermelhaPrototypeWorld::ToggleInteriorCutaway()
{
    if (!bInteriorCutawayActive && AvailableInteriorBuildingIds.Num() > 0)
    {
        APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
        APawn* PlayerPawn = PC ? PC->GetPawn() : nullptr;
        if (PlayerPawn)
        {
            float BestDistanceSquared = MAX_flt;
            TArray<int32> VisitedIds;
            for (int32 PartIndex = 0; PartIndex < InteriorRoomParts.Num(); ++PartIndex)
            {
                if (!InteriorRoomParts[PartIndex] || !InteriorRoomBuildingIds.IsValidIndex(PartIndex)) continue;
                const int32 CandidateId = InteriorRoomBuildingIds[PartIndex];
                if (CandidateId == INDEX_NONE || VisitedIds.Contains(CandidateId)) continue;
                VisitedIds.Add(CandidateId);
                const float DistanceSquared = FVector::DistSquared(PlayerPawn->GetActorLocation(), InteriorRoomParts[PartIndex]->GetComponentLocation());
                if (DistanceSquared < BestDistanceSquared)
                {
                    BestDistanceSquared = DistanceSquared;
                    SelectedInteriorBuildingId = CandidateId;
                }
            }
            SelectFirstInteriorFloor();
        }
    }
    ApplyInteriorCutaway(!bInteriorCutawayActive);
}

void ACostaVermelhaPrototypeWorld::NextInteriorBuilding()
{
    if (AvailableInteriorBuildingIds.Num() == 0) return;
    int32 CurrentIndex = AvailableInteriorBuildingIds.IndexOfByKey(SelectedInteriorBuildingId);
    CurrentIndex = CurrentIndex == INDEX_NONE ? 0 : (CurrentIndex + 1) % AvailableInteriorBuildingIds.Num();
    SelectedInteriorBuildingId = AvailableInteriorBuildingIds[CurrentIndex];
    SelectFirstInteriorFloor();
    RefreshInteriorCutaway();
}

void ACostaVermelhaPrototypeWorld::PreviousInteriorFloor()
{
    ChangeInteriorFloor(-1);
}

void ACostaVermelhaPrototypeWorld::NextInteriorFloor()
{
    ChangeInteriorFloor(1);
}

void ACostaVermelhaPrototypeWorld::ChangeInteriorFloor(int32 Direction)
{
    if (!bInteriorCutawayActive) return;
    SelectAdjacentInteriorFloor(Direction);
    RefreshInteriorCutaway();
}

void ACostaVermelhaPrototypeWorld::SelectFirstInteriorFloor()
{
    SelectedInteriorFloor = MAX_int32;
    for (int32 PartIndex = 0; PartIndex < InteriorRoomParts.Num(); ++PartIndex)
    {
        if (InteriorRoomBuildingIds.IsValidIndex(PartIndex) && InteriorRoomBuildingIds[PartIndex] == SelectedInteriorBuildingId &&
            InteriorRoomFloorIds.IsValidIndex(PartIndex))
        {
            SelectedInteriorFloor = FMath::Min(SelectedInteriorFloor, InteriorRoomFloorIds[PartIndex]);
        }
    }
    if (SelectedInteriorFloor == MAX_int32) SelectedInteriorFloor = 1;
}

void ACostaVermelhaPrototypeWorld::SelectAdjacentInteriorFloor(int32 Direction)
{
    TArray<int32> Floors;
    for (int32 PartIndex = 0; PartIndex < InteriorRoomParts.Num(); ++PartIndex)
    {
        if (InteriorRoomBuildingIds.IsValidIndex(PartIndex) && InteriorRoomBuildingIds[PartIndex] == SelectedInteriorBuildingId &&
            InteriorRoomFloorIds.IsValidIndex(PartIndex))
        {
            Floors.AddUnique(InteriorRoomFloorIds[PartIndex]);
        }
    }
    Floors.Sort();
    if (Floors.Num() == 0) return;
    int32 CurrentIndex = Floors.IndexOfByKey(SelectedInteriorFloor);
    if (CurrentIndex == INDEX_NONE) CurrentIndex = 0;
    else CurrentIndex = FMath::Clamp(CurrentIndex + Direction, 0, Floors.Num() - 1);
    SelectedInteriorFloor = Floors[CurrentIndex];
}

void ACostaVermelhaPrototypeWorld::RefreshInteriorCutaway()
{
    if (!bInteriorCutawayActive) return;
    UE_LOG(LogTemp, Display, TEXT("Costa Vermelha: cutaway floor selection refreshed."));
    for (int32 PartIndex = 0; PartIndex < CutawayShellParts.Num(); ++PartIndex)
    {
        if (!CutawayShellParts[PartIndex]) continue;
        const bool bSelectedShell = CutawayShellBuildingIds.IsValidIndex(PartIndex) &&
            CutawayShellBuildingIds[PartIndex] == SelectedInteriorBuildingId;
        CutawayShellParts[PartIndex]->SetVisibility(!bSelectedShell, false);
        CutawayShellParts[PartIndex]->SetHiddenInGame(bSelectedShell, false);
    }
    for (int32 PartIndex = 0; PartIndex < InteriorRoomParts.Num(); ++PartIndex)
    {
        if (!InteriorRoomParts[PartIndex]) continue;
        const bool bSelectedRoom = InteriorRoomBuildingIds.IsValidIndex(PartIndex) &&
            InteriorRoomBuildingIds[PartIndex] == SelectedInteriorBuildingId &&
            InteriorRoomFloorIds.IsValidIndex(PartIndex) && InteriorRoomFloorIds[PartIndex] == SelectedInteriorFloor;
        InteriorRoomParts[PartIndex]->SetVisibility(bSelectedRoom, false);
        InteriorRoomParts[PartIndex]->SetHiddenInGame(!bSelectedRoom, false);
    }
}

void ACostaVermelhaPrototypeWorld::ApplyInteriorCutaway(bool bEnable)
{
    bInteriorCutawayActive = bEnable;
    if (bEnable)
    {
        RefreshInteriorCutaway();
    }
    else
    {
        for (int32 PartIndex = 0; PartIndex < CutawayShellParts.Num(); ++PartIndex)
        {
            if (!CutawayShellParts[PartIndex]) continue;
            CutawayShellParts[PartIndex]->SetVisibility(true, false);
            CutawayShellParts[PartIndex]->SetHiddenInGame(false, false);
        }
        for (UStaticMeshComponent* RoomPart : InteriorRoomParts)
        {
            if (!RoomPart) continue;
            RoomPart->SetVisibility(false, false);
            RoomPart->SetHiddenInGame(true, false);
        }
    }
    if (bEnable)
    {
        UE_LOG(LogTemp, Display, TEXT("Costa Vermelha: interior cutaway on; collision unchanged."));
    }
    else
    {
        UE_LOG(LogTemp, Display, TEXT("Costa Vermelha: interior cutaway off; collision unchanged."));
    }
}

void ACostaVermelhaPrototypeWorld::BuildBlockout()
{
    const FLinearColor Sand(0.58f, 0.48f, 0.32f, 1.0f);
    const FLinearColor Asphalt(0.10f, 0.12f, 0.14f, 1.0f);
    const FLinearColor Concrete(0.42f, 0.43f, 0.42f, 1.0f);
    const FLinearColor White(0.78f, 0.76f, 0.67f, 1.0f);
    const FLinearColor Yellow(0.95f, 0.62f, 0.12f, 1.0f);
    const FLinearColor Green(0.12f, 0.30f, 0.13f, 1.0f);
    const FLinearColor Trunk(0.22f, 0.13f, 0.07f, 1.0f);
    const FLinearColor Water(0.035f, 0.22f, 0.30f, 1.0f);
    auto AddFacadeDoor = [this](const FString& Prefix, float X, float FrontY, float Z, float Width, float Height, float Outward, const FLinearColor& Leaf)
    {
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("%s_Frame"), *Prefix), FVector(X, FrontY + Outward * 3.0f, Z), FVector((Width + 18.0f) / 100.0f, 0.07f, (Height + 18.0f) / 100.0f), FLinearColor(0.90f,0.85f,0.74f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("%s_Leaf"), *Prefix), FVector(X, FrontY + Outward * 8.0f, Z), FVector(Width / 100.0f, 0.05f, Height / 100.0f), Leaf, false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("%s_Glass"), *Prefix), FVector(X, FrontY + Outward * 11.0f, Z + Height * 0.27f), FVector(Width * 0.58f / 100.0f, 0.02f, Height * 0.27f / 100.0f), FLinearColor(0.59f,0.75f,0.76f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("%s_Handle"), *Prefix), FVector(X + Width * 0.30f, FrontY + Outward * 12.0f, Z - Height * 0.05f), FVector(4.0f/100.0f, 0.025f, 14.0f/100.0f), FLinearColor(0.84f,0.69f,0.38f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("%s_Lintel"), *Prefix), FVector(X, FrontY + Outward * 5.0f, Z + Height * 0.55f), FVector((Width + 24.0f) / 100.0f, 0.07f, 0.05f), FLinearColor(0.72f,0.59f,0.36f), false);
    };

    // Lightweight collision-free furnished room kit, placed at every declared floor.
    // Geometry/tinted color bands approximate wood, stone, wallpaper and upholstery; these are not texture assets.
    auto AddFurnishedRoom = [this](int32 BuildingIndex, int32 FloorIndex,
        const FVector& Center, float WidthCm, float DepthCm, float FloorZ, bool bCommercial, bool bOffice, float StairRiseCm = 180.0f)
    {
        const float W = FMath::Max(240.0f, WidthCm), D = FMath::Max(220.0f, DepthCm);
        // Room dimensions are authored in logical map-centimetres. AddPrimitive scales
        // component sizes and positions by the map factors, so do not shrink RoomScale here.
        // Only convert furniture offsets back to the logical location frame.
        const float UX = W / 3.2f, UY = D / 5.0f;
        auto RoomScale = [](float Width, float Depth, float Height)
        {
            return FVector(Width / 100.0f, Depth / 100.0f, Height / 100.0f);
        };
        const float Z = FloorZ;
        // Every furnished floor receives a visible stair flight in the same room corner; these are decorative/no-collision in this blockout.
        const float StairWidthCm = FMath::Clamp(W * 0.20f, 38.0f, 92.0f);
        const float StairDepthCm = FMath::Clamp(D * 0.035f, 8.0f, 24.0f);
        const float StairRunCm = FMath::Min(D * 0.48f, FMath::Max(92.0f, StairWidthCm * 2.35f));
        const int32 StairSteps = 14;
        for (int32 Step = 0; Step < StairSteps; ++Step)
        {
            const float T = (Step + 0.5f) / StairSteps;
            const float StairX = Center.X + UX * 0.29f;
            const float StairY = Center.Y - UY * 0.31f + StairRunCm * T;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorStair_%04d_%02d_Step_%02d"), BuildingIndex, FloorIndex + 1, Step + 1),
                FVector(StairX, StairY, Z + StairRiseCm * T + 8.0f),
                RoomScale(StairWidthCm, StairDepthCm, 12.0f), Step % 2 ? FLinearColor(0.55f,0.40f,0.28f) : FLinearColor(0.63f,0.48f,0.33f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorStair_%04d_%02d_Riser_%02d"), BuildingIndex, FloorIndex + 1, Step + 1),
                FVector(StairX, StairY - StairDepthCm * 0.45f, Z + StairRiseCm * T * 0.5f + StairRiseCm / (2.0f * StairSteps) + 5.0f),
                RoomScale(StairWidthCm, 3.0f, FMath::Abs(StairRiseCm) / StairSteps), FLinearColor(0.43f,0.31f,0.22f), false);
        }
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            for (int32 Post = 0; Post < 6; ++Post)
            {
                const float T = (Post * 2.6f + 0.5f) / StairSteps;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorStair_%04d_%02d_Rail_%d_%d"), BuildingIndex, FloorIndex + 1, Side, Post + 1),
                    FVector(Center.X + UX * 0.29f + Side * (StairWidthCm * 0.54f), Center.Y - UY * 0.31f + StairRunCm * T, Z + StairRiseCm * T + 34.0f),
                    RoomScale(4.0f, 4.0f, 52.0f), FLinearColor(0.44f,0.32f,0.22f), false);
            }
        }
        // Six numbered apartment entry doors per upper residential/office floor, three on each corridor side.
        // They are intentionally non-colliding cutaway details; room selection remains handled by the preview controls.
        const float ApartmentDoorWidth = FMath::Clamp(W * 0.075f, 34.0f, 66.0f);
        const float ApartmentDoorHeight = 132.0f;
        for (int32 Apartment = 0; Apartment < 6; ++Apartment)
        {
            const int32 Side = Apartment < 3 ? -1 : 1;
            const int32 Slot = Apartment % 3;
            const float DoorX = Center.X + (Slot - 1) * UX * 0.32f;
            const float DoorY = Center.Y + Side * UY * 0.045f;
            const float FaceY = DoorY - Side * 4.0f;
            const FString ApartmentPrefix = FString::Printf(TEXT("ApartmentDoor_%04d_%02d_%02d"), BuildingIndex, FloorIndex + 1, Apartment + 1);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ApartmentFrame_%04d_%02d_%02d"), BuildingIndex, FloorIndex + 1, Apartment + 1),
                FVector(DoorX, FaceY, Z + ApartmentDoorHeight * 0.48f),
                RoomScale(ApartmentDoorWidth + 14.0f, 7.0f, ApartmentDoorHeight + 14.0f), FLinearColor(0.83f,0.78f,0.67f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ApartmentLeaf_%04d_%02d_%02d"), BuildingIndex, FloorIndex + 1, Apartment + 1),
                FVector(DoorX, FaceY + Side * 5.0f, Z + ApartmentDoorHeight * 0.48f),
                RoomScale(ApartmentDoorWidth, 6.0f, ApartmentDoorHeight), FLinearColor(0.42f,0.29f,0.19f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ApartmentHandle_%04d_%02d_%02d"), BuildingIndex, FloorIndex + 1, Apartment + 1),
                FVector(DoorX + ApartmentDoorWidth * 0.28f, FaceY + Side * 9.0f, Z + ApartmentDoorHeight * 0.43f),
                RoomScale(4.0f, 3.0f, 13.0f), FLinearColor(0.84f,0.71f,0.37f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ApartmentNumberPlate_%04d_%02d_%02d"), BuildingIndex, FloorIndex + 1, Apartment + 1),
                FVector(DoorX, FaceY + Side * 12.0f, Z + ApartmentDoorHeight + 18.0f),
                RoomScale(ApartmentDoorWidth * 0.72f, 3.0f, 22.0f), FLinearColor(0.12f,0.23f,0.28f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorFloor_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X, Center.Y, Z + 4.0f), RoomScale(W - 22.0f, D - 22.0f, 8.0f), FLinearColor(0.48f,0.34f,0.22f), false);
        // Shared interior finish pass: windows, wall art, warm ceiling lamps and floor plant.
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorWindowFrame_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X - UX * 0.29f, Center.Y + UY * 0.35f, Z + 104.0f),
            RoomScale(W * 0.20f, 5.0f, 78.0f), FLinearColor(0.91f,0.86f,0.73f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorWindowGlass_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X - UX * 0.29f, Center.Y + UY * 0.35f - 3.0f, Z + 104.0f),
            RoomScale(W * 0.17f, 3.0f, 64.0f), FLinearColor(0.42f,0.61f,0.64f), false);
        if (!bCommercial && !bOffice)
        {
            // A wide private balcony with a parapet and glazed guardrail extends the residential floor plate.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBalconySlab_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X, Center.Y + UY * 0.60f, Z + 2.0f), RoomScale(W * 0.84f, D * 0.22f, 6.0f), FLinearColor(0.65f,0.59f,0.48f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBalconyParapet_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X, Center.Y + UY * 0.70f, Z + 31.0f), RoomScale(W * 0.84f, 4.0f, 56.0f), FLinearColor(0.82f,0.80f,0.73f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBalconyGlassRail_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X, Center.Y + UY * 0.70f - 3.0f, Z + 48.0f), RoomScale(W * 0.78f, 3.0f, 34.0f), FLinearColor(0.47f,0.65f,0.67f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBalconyBench_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.25f, Center.Y + UY * 0.61f, Z + 20.0f), RoomScale(W * 0.16f, D * 0.08f, 5.0f), FLinearColor(0.42f,0.31f,0.20f), false);
            // Compact washroom fixtures for residential interiors, kept at the rear corner so the cutaway stays readable.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathTileFloor_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.34f, Center.Y + UY * 0.30f, Z + 9.0f), RoomScale(W * 0.18f, D * 0.18f, 3.0f), FLinearColor(0.77f,0.78f,0.74f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathPartition_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.17f, Center.Y + UY * 0.30f, Z + 74.0f), RoomScale(4.0f, D * 0.18f, 138.0f), FLinearColor(0.72f,0.68f,0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathShowerTray_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.37f, Center.Y + UY * 0.37f, Z + 20.0f), RoomScale(W * 0.13f, D * 0.07f, 7.0f), FLinearColor(0.88f,0.89f,0.85f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathGlass_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.45f, Center.Y + UY * 0.37f, Z + 76.0f), RoomScale(3.0f, D * 0.07f, 108.0f), FLinearColor(0.52f,0.71f,0.73f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathToilet_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.25f, Center.Y + UY * 0.25f, Z + 26.0f), RoomScale(W * 0.07f, D * 0.05f, 28.0f), FLinearColor(0.91f,0.90f,0.85f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathVanity_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.42f, Center.Y + UY * 0.19f, Z + 41.0f), RoomScale(W * 0.10f, D * 0.06f, 8.0f), FLinearColor(0.48f,0.35f,0.23f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathMirror_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.42f, Center.Y + UY * 0.19f, Z + 83.0f), RoomScale(W * 0.10f, 3.0f, 34.0f), FLinearColor(0.48f,0.64f,0.66f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathShowerHead_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.34f, Center.Y + UY * 0.32f, Z + 138.0f), RoomScale(12.0f, 12.0f, 4.0f), FLinearColor(0.60f,0.66f,0.66f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorKitchenSink_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.27f, Center.Y + UY * 0.29f, Z + 66.0f), RoomScale(W * 0.045f, D * 0.05f, 4.0f), FLinearColor(0.48f,0.62f,0.64f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorKitchenBacksplash_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.27f, Center.Y + UY * 0.22f, Z + 48.0f), RoomScale(W * 0.16f, 3.0f, 26.0f), FLinearColor(0.68f,0.75f,0.71f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBedroomDivider_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.02f, Center.Y - UY * 0.02f, Z + 48.0f), RoomScale(4.0f, D * 0.22f, 76.0f), FLinearColor(0.67f,0.60f,0.48f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBathTowel_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.22f, Center.Y + UY * 0.40f, Z + 58.0f), RoomScale(W * 0.08f, 3.0f, 24.0f), FLinearColor(0.52f,0.67f,0.65f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorKitchenTap_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.27f, Center.Y + UY * 0.28f, Z + 73.0f), RoomScale(3.0f, 3.0f, 12.0f), FLinearColor(0.62f,0.67f,0.65f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBedsideTable_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.39f, Center.Y - UY * 0.17f, Z + 34.0f), RoomScale(W * 0.09f, D * 0.08f, 30.0f), FLinearColor(0.41f,0.29f,0.19f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorBedsideLamp_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.39f, Center.Y - UY * 0.17f, Z + 60.0f), RoomScale(12.0f, 12.0f, 26.0f), FLinearColor(0.89f,0.75f,0.49f), false);
        }
        if (bCommercial)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorWaitingBench_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.02f, Center.Y - UY * 0.02f, Z + 30.0f), RoomScale(W * 0.12f, D * 0.08f, 8.0f), FLinearColor(0.27f,0.36f,0.38f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorCounterSign_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.22f, Center.Y + UY * 0.12f, Z + 130.0f), RoomScale(W * 0.18f, 3.0f, 18.0f), FLinearColor(0.84f,0.75f,0.50f), false);
        }
        if (bOffice)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorMeetingTable_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.10f, Center.Y + UY * 0.16f, Z + 42.0f), RoomScale(W * 0.20f, D * 0.10f, 7.0f), FLinearColor(0.47f,0.32f,0.19f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorOfficeNoticeBoard_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.31f, Center.Y + UY * 0.03f, Z + 100.0f), RoomScale(W * 0.18f, 4.0f, 50.0f), FLinearColor(0.32f,0.40f,0.42f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorWallArtFrame_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X + UX * 0.31f, Center.Y - UY * 0.35f, Z + 102.0f),
            RoomScale(48.0f, 5.0f, 52.0f), FLinearColor(0.35f,0.25f,0.17f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorWallArt_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X + UX * 0.31f, Center.Y - UY * 0.35f - 3.0f, Z + 102.0f),
            RoomScale(38.0f, 3.0f, 40.0f), FLinearColor(0.39f,0.58f,0.55f), false);
        for (int32 Lamp = 0; Lamp < 2; ++Lamp)
        {
            const float LampX = Center.X + (Lamp == 0 ? -UX * 0.24f : UX * 0.24f);
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("InteriorCeilingLamp_%04d_%02d_%d"), BuildingIndex, FloorIndex + 1, Lamp + 1),
                FVector(LampX, Center.Y, Z + 165.0f), FVector(0.12f,0.12f,0.035f), FLinearColor(0.92f,0.81f,0.56f), false);
        }
        AddPrimitive(CylinderMesh, *FString::Printf(TEXT("InteriorPlantPot_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X - UX * 0.36f, Center.Y + UY * 0.22f, Z + 23.0f), FVector(0.12f,0.12f,0.28f), FLinearColor(0.42f,0.31f,0.21f), false);
        AddPrimitive(SphereMesh, *FString::Printf(TEXT("InteriorPlantLeaves_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X - UX * 0.36f, Center.Y + UY * 0.22f, Z + 44.0f), FVector(0.30f,0.30f,0.30f), FLinearColor(0.23f,0.42f,0.24f), false);
        for (int32 Board = 0; Board < 6; ++Board)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorFloorGrain_%04d_%02d_%d"), BuildingIndex, FloorIndex + 1, Board + 1),
                FVector(Center.X, Center.Y - UY * 0.35f + Board * UY * 0.14f, Z + 9.0f), RoomScale(W * 0.82f, 3.0f, 1.8f), Board % 2 ? FLinearColor(0.58f,0.42f,0.28f) : FLinearColor(0.66f,0.49f,0.32f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorRug_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X, Center.Y - UY * 0.12f, Z + 13.0f), RoomScale(W * 0.42f, D * 0.34f, 3.5f), FLinearColor(0.46f,0.28f,0.22f), false);
        for (int32 RugStripe = 0; RugStripe < 4; ++RugStripe)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorRugStripe_%04d_%02d_%d"), BuildingIndex, FloorIndex + 1, RugStripe + 1),
                FVector(Center.X - UX * 0.15f + RugStripe * UX * 0.10f, Center.Y - UY * 0.12f, Z + 15.5f),
                RoomScale(2.0f, D * 0.29f, 1.2f), RugStripe % 2 ? FLinearColor(0.66f,0.50f,0.35f) : FLinearColor(0.30f,0.22f,0.18f), false);
        if (bCommercial)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorServiceCounter_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.24f, Center.Y + UY * 0.14f, Z + 48.0f), RoomScale(W * 0.24f, D * 0.12f, 75.0f), FLinearColor(0.38f,0.25f,0.15f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorDisplayShelf_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.30f, Center.Y - UY * 0.14f, Z + 52.0f), RoomScale(W * 0.22f, 50.0f, 8.0f), FLinearColor(0.61f,0.45f,0.28f), false);
            for (int32 Product = 0; Product < 3; ++Product)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorProduct_%04d_%02d_%d"), BuildingIndex, FloorIndex + 1, Product + 1),
                    FVector(Center.X + UX * (0.23f + Product * 0.07f), Center.Y - UY * 0.14f, Z + 68.0f),
                    RoomScale(16.0f, 18.0f, 24.0f + (Product % 2) * 8.0f), Product == 1 ? FLinearColor(0.72f,0.37f,0.24f) : FLinearColor(0.34f,0.57f,0.55f), false);
        }
        else if (bOffice)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorDesk_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.20f, Center.Y - UY * 0.10f, Z + 38.0f), RoomScale(W * 0.25f, D * 0.13f, 8.0f), FLinearColor(0.38f,0.26f,0.16f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorMonitor_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.20f, Center.Y - UY * 0.10f, Z + 66.0f), RoomScale(W * 0.10f, 5.0f, 28.0f), FLinearColor(0.12f,0.20f,0.23f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorOfficeChair_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.20f, Center.Y + UY * 0.02f, Z + 25.0f), RoomScale(42.0f, 42.0f, 48.0f), FLinearColor(0.25f,0.30f,0.32f), false);
        }
        else
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorSofa_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X + UX * 0.20f, Center.Y - UY * 0.20f, Z + 36.0f), RoomScale(W * 0.25f, D * 0.14f, 42.0f), FLinearColor(0.25f,0.36f,0.38f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorDiningTable_%04d_%02d"), BuildingIndex, FloorIndex + 1),
                FVector(Center.X - UX * 0.24f, Center.Y + UY * 0.18f, Z + 38.0f), RoomScale(W * 0.20f, D * 0.12f, 7.0f), FLinearColor(0.43f,0.29f,0.17f), false);
            for (int32 Seat = 0; Seat < 2; ++Seat)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorDiningChair_%04d_%02d_%d"), BuildingIndex, FloorIndex + 1, Seat + 1),
                    FVector(Center.X - UX * 0.24f + (Seat ? UX * 0.14f : -UX * 0.14f), Center.Y + UY * 0.18f, Z + 23.0f),
                    RoomScale(38.0f, 38.0f, 46.0f), FLinearColor(0.39f,0.29f,0.20f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorCabinet_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X + UX * 0.34f, Center.Y + UY * 0.24f, Z + 42.0f), RoomScale(W * 0.12f, D * 0.11f, 72.0f), FLinearColor(0.42f,0.30f,0.19f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorWallFinish_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X, Center.Y - UY * 0.49f, Z + 105.0f), RoomScale(W * 0.42f, 3.5f, 28.0f), FLinearColor(0.70f,0.62f,0.49f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorWallWainscot_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X, Center.Y - UY * 0.49f, Z + 48.0f), RoomScale(W * 0.66f, 3.0f, 44.0f), FLinearColor(0.53f,0.44f,0.34f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorSideWallL_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X - UX * 0.49f, Center.Y, Z + 68.0f), RoomScale(3.5f, D * 0.76f, 126.0f), FLinearColor(0.68f,0.60f,0.48f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorSideWallR_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X + UX * 0.49f, Center.Y, Z + 68.0f), RoomScale(3.5f, D * 0.76f, 126.0f), FLinearColor(0.68f,0.60f,0.48f), false);
        AddPrimitive(CylinderMesh, *FString::Printf(TEXT("InteriorPlanter_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X - UX * 0.36f, Center.Y + UY * 0.34f, Z + 16.0f), RoomScale(18.0f,18.0f,20.0f), FLinearColor(0.31f,0.22f,0.15f), false);
        AddPrimitive(SphereMesh, *FString::Printf(TEXT("InteriorPlant_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X - UX * 0.36f, Center.Y + UY * 0.34f, Z + 42.0f), RoomScale(34.0f,30.0f,40.0f), FLinearColor(0.20f,0.39f,0.22f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("InteriorLight_%04d_%02d"), BuildingIndex, FloorIndex + 1),
            FVector(Center.X + UX * 0.10f, Center.Y, Z + 148.0f), RoomScale(26.0f,26.0f,12.0f), FLinearColor(0.88f,0.73f,0.44f), false);
    };
    // Ground slab top is Z=0 uu; boulevard asphalt top is Z=29 uu. Spawn center is Z=130 uu.
    AddPrimitive(CubeMesh, TEXT("GroundPlane"), FVector(0.0f, 0.0f, -25.0f),
        FVector(260.0f, 260.0f, 0.5f), Sand);

    // Wide connected boulevard with painted cycle tracks, separators and broad sidewalks.
    // Extend the main avenue west/east across the full N-S grid, not only the central three junctions.
    AddPrimitive(CubeMesh, TEXT("MainBoulevard"), FVector(-1300.0f, 0.0f, 27.0f),
        FVector(150.0f, 3.7f, 0.04f), Asphalt);
    for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
    {
        const int32 Side = SideIndex == 0 ? -1 : 1;
        // Split these broad overlays around the actual boulevard/grid crossing at X=1000.
        // This prevents the blocking sidewalk slab and decorative cycle lane from sitting on top
        // of the perpendicular street. The asphalt beneath remains continuous and walkable.
        const float BoulevardRunCenters[] = { 95.0f, 1555.0f };
        const float BoulevardRunWidths[] = { 1490.0f, 790.0f };
        for (int32 Run = 0; Run < UE_ARRAY_COUNT(BoulevardRunCenters); ++Run)
        {
            const float CenterX = BoulevardRunCenters[Run], Width = BoulevardRunWidths[Run];
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CycleTrack_%d_Run_%d"), Side, Run + 1),
                FVector(CenterX, Side * 2.45f * 100.0f, 32.5f), FVector(Width / 100.0f, 0.58f, 0.012f),
                FLinearColor(0.08f, 0.34f, 0.25f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CycleTrackOuterLine_%d_Run_%d"), Side, Run + 1),
                FVector(CenterX, Side * 3.11f * 100.0f, 34.0f), FVector(Width / 100.0f, 0.045f, 0.012f), White, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CycleTrackInnerLine_%d_Run_%d"), Side, Run + 1),
                FVector(CenterX, Side * 1.80f * 100.0f, 34.0f), FVector(Width / 100.0f, 0.045f, 0.012f), White, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardSidewalk_%d_Run_%d"), Side, Run + 1),
                FVector(CenterX, Side * 4.3f * 100.0f, 35.0f), FVector(Width / 100.0f, 1.5f, 0.12f), Concrete);
        }
    }
    // Former cross-streets removed: they intersected the oversized building footprints.
    for (int32 Index = 0; Index < 18; ++Index)
    {
        const float DashX = -700.0f + Index * 300.0f;
        // Keep a clear zebra bay at each main junction; do not paint the yellow centerline across it.
        if (FMath::Abs(DashX + 800.0f) < 600.0f || FMath::Abs(DashX - 1000.0f) < 600.0f || FMath::Abs(DashX - 2800.0f) < 600.0f)
            continue;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardDash_%02d"), Index + 1),
            FVector(DashX, 0.0f, 31.0f), FVector(0.64f, 0.02f, 0.025f), Yellow, false);
    }


    // Flat bicycle pictograms on both protected cycle tracks, clear of marked crossings.
    const float BicycleMarkXs[] = { -1500.0f, 2000.0f };
    for (int32 MarkIndex = 0; MarkIndex < UE_ARRAY_COUNT(BicycleMarkXs); ++MarkIndex)
    {
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float X = BicycleMarkXs[MarkIndex], Y = Side * 248.0f;
            const FLinearColor MarkColor(0.88f, 0.90f, 0.85f);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BicyclePictogramWheel_%02d_%d_L"), MarkIndex + 1, Side),
                FVector(X - 48.0f, Y, 38.0f), FVector(0.44f, 0.44f, 0.04f), MarkColor, false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BicyclePictogramWheel_%02d_%d_R"), MarkIndex + 1, Side),
                FVector(X + 48.0f, Y, 38.0f), FVector(0.44f, 0.44f, 0.04f), MarkColor, false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BicyclePictogramHub_%02d_%d_L"), MarkIndex + 1, Side),
                FVector(X - 48.0f, Y, 40.0f), FVector(0.26f, 0.26f, 0.02f), FLinearColor(0.08f, 0.34f, 0.25f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BicyclePictogramHub_%02d_%d_R"), MarkIndex + 1, Side),
                FVector(X + 48.0f, Y, 40.0f), FVector(0.26f, 0.26f, 0.02f), FLinearColor(0.08f, 0.34f, 0.25f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BicyclePictogramFrame_%02d_%d"), MarkIndex + 1, Side),
                FVector(X, Y, 40.0f), FVector(0.76f, 0.06f, 0.04f), MarkColor, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BicyclePictogramFrameDiag_%02d_%d"), MarkIndex + 1, Side),
                FVector(X - 20.0f, Y + Side * 24.0f, 40.0f), FVector(0.44f, 0.06f, 0.04f), MarkColor, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BicyclePictogramSaddle_%02d_%d"), MarkIndex + 1, Side),
                FVector(X - 25.0f, Y + Side * 35.0f, 43.0f), FVector(0.28f, 0.06f, 0.04f), MarkColor, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BicyclePictogramHandle_%02d_%d"), MarkIndex + 1, Side),
                FVector(X + 34.0f, Y + Side * 32.0f, 48.0f), FVector(0.26f, 0.06f, 0.04f), MarkColor, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BicyclePictogramCrank_%02d_%d"), MarkIndex + 1, Side),
                FVector(X - 2.0f, Y + Side * 18.0f, 48.0f), FVector(0.06f, 0.34f, 0.04f), MarkColor, false);
        }
    }

    // Flat directional arrows on each protected cycle track: opposite flow directions, repeated twice.
    const float CycleArrowXs[] = { -1300.0f, -1050.0f, 2200.0f, 2450.0f };
    for (int32 ArrowIndex = 0; ArrowIndex < UE_ARRAY_COUNT(CycleArrowXs); ++ArrowIndex)
    {
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float X = CycleArrowXs[ArrowIndex], Y = Side * 248.0f;
            const float Direction = Side == 1 ? 1.0f : -1.0f;
            const FLinearColor ArrowColor(0.88f, 0.90f, 0.85f);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CycleArrowStem_%02d_%d"), ArrowIndex + 1, Side),
                FVector(X + Direction * 4.0f, Y, 40.0f), FVector(0.80f, 0.12f, 0.04f), ArrowColor, false);
            for (int32 WingIndex = 0; WingIndex < 2; ++WingIndex)
            {
                const float WingY = WingIndex == 0 ? 24.0f : -24.0f;
                const float DX = -Direction * 26.0f, DY = WingY;
                const float WingYaw = FMath::RadiansToDegrees(FMath::Atan2(DY, DX));
                const FVector Midpoint(X + Direction * 31.0f, Y + WingY * 0.5f, 40.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("CycleArrowWing_%02d_%d_%d"), ArrowIndex + 1, Side, WingIndex + 1),
                    Midpoint, FVector(FMath::Sqrt(DX * DX + DY * DY) / 100.0f, 0.10f, 0.04f), ArrowColor, false, FRotator(0.0f, WingYaw, 0.0f));
            }
        }
    }

    // Dense connected neighborhood grid, added to fill the large empty areas seen in the preview.
    const float GridStreetYs[] = { -11350.0f, -8450.0f, -5600.0f, -4600.0f, -1800.0f, 1450.0f, 4200.0f, 4800.0f };
    const float GridStreetXs[] = { -8400.0f, -7000.0f, -5600.0f, -4200.0f, -2800.0f, -800.0f, 1000.0f, 2800.0f, 4200.0f, 5600.0f };
    for (int32 Street = 0; Street < UE_ARRAY_COUNT(GridStreetYs); ++Street)
    {
        const float StreetY = GridStreetYs[Street];
        const bool bTowerBuffer = FMath::IsNearlyEqual(StreetY, -1800.0f);
        const int32 RunCount = bTowerBuffer ? 2 : 1;
        for (int32 Run = 0; Run < RunCount; ++Run)
        {
            const float CenterX = bTowerBuffer ? (Run == 0 ? -7225.0f : 4750.0f) : -1300.0f;
            const float RunWidth = bTowerBuffer ? (Run == 0 ? 3150.0f : 2200.0f) : 15000.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("GridStreet_EW_%02d_%02d"), Street + 1, Run + 1),
                FVector(CenterX, StreetY, 28.0f), FVector(RunWidth / 100.0f, 4.2f, 0.08f), Asphalt);
            const int32 DashCount = FMath::FloorToInt(RunWidth / 800.0f);
            for (int32 Dash = 0; Dash < DashCount; ++Dash)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("GridStreet_EW_Dash_%02d_%02d_%02d"), Street + 1, Run + 1, Dash + 1),
                    FVector(CenterX - RunWidth * 0.5f + 400.0f + Dash * 800.0f, StreetY, 33.0f),
                    FVector(1.8f, 0.12f, 0.03f), Yellow, false);
        }
    }
    // Continuous north-south links connect every east-west avenue and the main boulevard.
    for (int32 Street = 0; Street < UE_ARRAY_COUNT(GridStreetXs); ++Street)
    {
        const float StreetX = GridStreetXs[Street];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("HousingStreet_NS_Continuous_%02d"), Street + 1),
            FVector(StreetX, -3275.0f, 28.0f), FVector(4.2f, 161.5f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 32; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("HousingStreet_NS_ContinuousDash_%02d_%02d"), Street + 1, Dash + 1),
                FVector(StreetX, -11350.0f + 250.0f + Dash * 500.0f, 33.0f), FVector(0.12f, 1.4f, 0.03f), Yellow, false);
    }
    // Clearly marked zebra crossings at selected four-way junctions in the residential grid.
    const float CrosswalkXs[] = { -8400.0f, -7000.0f, -5600.0f, -4200.0f, -2800.0f, -800.0f, 1000.0f, 2800.0f, 4200.0f, 5600.0f };
    const float CrosswalkYs[] = { -11350.0f, -8450.0f, -5600.0f, -4600.0f, -1800.0f, 1450.0f, 4200.0f, 4800.0f };
    for (int32 Row = 0; Row < UE_ARRAY_COUNT(CrosswalkYs); ++Row)
    {
        for (int32 Column = 0; Column < UE_ARRAY_COUNT(CrosswalkXs); ++Column)
        {
            const float X = CrosswalkXs[Column], Y = CrosswalkYs[Row];
            for (int32 Stripe = -3; Stripe <= 3; ++Stripe)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("JunctionCrosswalkH_%02d_%02d_%02d"), Row, Column, Stripe + 4),
                    FVector(X + Stripe * 42.0f, Y, 34.0f), FVector(0.22f, 3.3f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("JunctionCrosswalkV_%02d_%02d_%02d"), Row, Column, Stripe + 4),
                    FVector(X, Y + Stripe * 42.0f, 34.0f), FVector(3.3f, 0.22f, 0.04f), White, false);
            }
            for (int32 Side = -1; Side <= 1; Side += 2)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("Junction_StopBarX_%02d_%02d_%d"), Row, Column, Side), FVector(X + Side * 150.0f, Y, 34.0f), FVector(0.08f, 3.3f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("Junction_StopBarY_%02d_%02d_%d"), Row, Column, Side), FVector(X, Y + Side * 150.0f, 34.0f), FVector(3.3f, 0.08f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("Junction_TactilePadX_%02d_%02d_%d"), Row, Column, Side), FVector(X + Side * 245.0f, Y, 35.0f), FVector(1.5f, 0.42f, 0.06f), FLinearColor(0.82f, 0.68f, 0.43f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("Junction_TactilePadY_%02d_%02d_%d"), Row, Column, Side), FVector(X, Y + Side * 245.0f, 35.0f), FVector(0.42f, 1.5f, 0.06f), FLinearColor(0.82f, 0.68f, 0.43f), false);
                for (int32 Rib = -2; Rib <= 2; ++Rib)
                {
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("Junction_TactileRibX_%02d_%02d_%d_%d"), Row, Column, Side, Rib + 3), FVector(X + Side * 245.0f, Y + Rib * 18.0f, 39.0f), FVector(1.32f, 0.025f, 0.02f), FLinearColor(0.55f, 0.42f, 0.24f), false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("Junction_TactileRibY_%02d_%02d_%d_%d"), Row, Column, Side, Rib + 3), FVector(X + Rib * 18.0f, Y + Side * 245.0f, 39.0f), FVector(0.025f, 1.32f, 0.02f), FLinearColor(0.55f, 0.42f, 0.24f), false);
                }
            }
        }
    }

    // Road-edge drainage grates repeat at the same neighborhood coordinates as the HTML preview; visual-only and non-colliding.
    const float DrainRows[] = { -11350.0f,-8450.0f,-5600.0f,-4600.0f,-1800.0f,1450.0f,4200.0f,4800.0f };
    const float DrainColumns[] = { -8400.0f,-7000.0f,-5600.0f,-4200.0f,-2800.0f,-800.0f,1000.0f,2800.0f,4200.0f,5600.0f };
    for(int32 Row=0;Row<UE_ARRAY_COUNT(DrainRows);++Row)
    {
        const float Y=DrainRows[Row];
        const float DrainXsSplit[]={-6000.0f,5000.0f};
        const float DrainXsFull[]={-6200.0f,-2000.0f,2000.0f,5000.0f};
        const bool bSplitDrainRow=FMath::IsNearlyEqual(Y,-1800.0f);
        const int32 DrainCount=bSplitDrainRow?UE_ARRAY_COUNT(DrainXsSplit):UE_ARRAY_COUNT(DrainXsFull);
        for(int32 Slot=0;Slot<DrainCount;++Slot)
        {
            const float X=bSplitDrainRow?DrainXsSplit[Slot]:DrainXsFull[Slot],CY=Y+185.0f;
            const FString Id=FString::Printf(TEXT("EW_%02d_%02d"),Row+1,Slot+1);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("NeighborhoodDrainFrame_EW_%s"),*Id),FVector(X,CY,34.0f),FVector(0.46f,0.18f,0.024f),FLinearColor(0.24f,0.28f,0.29f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("NeighborhoodDrainPlate_EW_%s"),*Id),FVector(X,CY,35.5f),FVector(0.42f,0.14f,0.012f),FLinearColor(0.45f,0.49f,0.47f),false);
            for(int32 SlotBar=-1;SlotBar<=1;++SlotBar)AddPrimitive(CubeMesh,*FString::Printf(TEXT("NeighborhoodDrainSlot_EW_%s_%d"),*Id,SlotBar+2),FVector(X,CY+SlotBar*5.0f,36.5f),FVector(0.40f,0.011f,0.012f),FLinearColor(0.19f,0.23f,0.24f),false);
        }
    }
    for(int32 Column=0;Column<UE_ARRAY_COUNT(DrainColumns);++Column)
    {
        const float X=DrainColumns[Column]+185.0f;
        const float DrainYs[]={-9900.0f,-2500.0f,2500.0f};
        for(int32 Slot=0;Slot<UE_ARRAY_COUNT(DrainYs);++Slot)
        {
            const float Y=DrainYs[Slot];
            const FString Id=FString::Printf(TEXT("NS_%02d_%02d"),Column+1,Slot+1);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("NeighborhoodDrainFrame_NS_%s"),*Id),FVector(X,Y,34.0f),FVector(0.18f,0.46f,0.024f),FLinearColor(0.24f,0.28f,0.29f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("NeighborhoodDrainPlate_NS_%s"),*Id),FVector(X,Y,35.5f),FVector(0.14f,0.42f,0.012f),FLinearColor(0.45f,0.49f,0.47f),false);
            for(int32 SlotBar=-1;SlotBar<=1;++SlotBar)AddPrimitive(CubeMesh,*FString::Printf(TEXT("NeighborhoodDrainSlot_NS_%s_%d"),*Id,SlotBar+2),FVector(X+SlotBar*5.0f,Y,36.5f),FVector(0.011f,0.40f,0.012f),FLinearColor(0.19f,0.23f,0.24f),false);
        }
    }

    // Expanded southern/northern bounds include the new amusement-park district.
    // Its uniform spatial scale is applied by AddPrimitive before each Static component is registered.
    bScalingParkComponents = true;
    AddPrimitive(CubeMesh, TEXT("AmusementParkAccessRoad"), FVector(0.0f, 5050.0f, 28.0f),
        FVector(4.2f, 17.0f, 0.08f), Asphalt);
    AddPrimitive(CubeMesh, TEXT("AmusementParkEntryPlaza"), FVector(0.0f, 5350.0f, 34.0f),
        FVector(42.0f, 2.2f, 0.08f), Concrete);
    AddPrimitive(CubeMesh, TEXT("AmusementParkGround"), FVector(0.0f, 6500.0f, 3.0f),
        FVector(90.0f, 50.0f, 0.06f), FLinearColor(0.20f, 0.39f, 0.20f), false);
    AddPrimitive(CubeMesh, TEXT("AmusementParkParking"), FVector(-6500.0f, 6500.0f, 4.0f),
        FVector(18.0f, 30.0f, 0.08f), FLinearColor(0.30f, 0.31f, 0.31f), false);
    AddPrimitive(CubeMesh, TEXT("AmusementParkMainPromenade"), FVector(0.0f, 6450.0f, 12.0f),
        FVector(4.6f, 40.0f, 0.14f), FLinearColor(0.72f, 0.67f, 0.55f), false);
    AddPrimitive(CubeMesh, TEXT("AmusementParkWestPromenade"), FVector(-2100.0f, 6900.0f, 13.0f),
        FVector(39.0f, 3.0f, 0.14f), FLinearColor(0.72f, 0.67f, 0.55f), false);
    AddPrimitive(CubeMesh, TEXT("AmusementParkEastPromenade"), FVector(1800.0f, 6900.0f, 13.0f),
        FVector(33.0f, 3.0f, 0.14f), FLinearColor(0.72f, 0.67f, 0.55f), false);
    AddPrimitive(CubeMesh, TEXT("AmusementParkNorthPromenade"), FVector(0.0f, 8100.0f, 13.0f),
        FVector(42.0f, 2.6f, 0.14f), FLinearColor(0.72f, 0.67f, 0.55f), false);
    // Static illustrative park directory, placed beyond the plaza edge and clear of the central approach.
    const float ParkDirectoryX = -2600.0f, ParkDirectoryY = 5350.0f;
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryFooting"), FVector(ParkDirectoryX,ParkDirectoryY,15.0f), FVector(1.05f,0.56f,0.16f), FLinearColor(0.31f,0.34f,0.33f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectorySupport"), FVector(ParkDirectoryX,ParkDirectoryY,115.0f), FVector(0.16f,0.18f,2.0f), FLinearColor(0.25f,0.31f,0.32f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryFrame"), FVector(ParkDirectoryX,ParkDirectoryY-8.0f,220.0f), FVector(1.55f,0.16f,1.18f), FLinearColor(0.25f,0.33f,0.35f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryMapPanel"), FVector(ParkDirectoryX,ParkDirectoryY-17.0f,220.0f), FVector(1.39f,0.03f,1.02f), FLinearColor(0.80f,0.82f,0.73f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryHeader"), FVector(ParkDirectoryX,ParkDirectoryY-20.0f,261.0f), FVector(1.30f,0.025f,0.14f), FLinearColor(0.18f,0.43f,0.39f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryRouteLine"), FVector(ParkDirectoryX,ParkDirectoryY-21.0f,213.0f), FVector(0.95f,0.025f,0.035f), FLinearColor(0.79f,0.47f,0.28f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryMapPath"), FVector(ParkDirectoryX+10.0f,ParkDirectoryY-22.0f,193.0f), FVector(0.04f,0.025f,0.48f), FLinearColor(0.30f,0.48f,0.39f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryLegendZoneA"), FVector(ParkDirectoryX-38.0f,ParkDirectoryY-23.0f,178.0f), FVector(0.13f,0.025f,0.08f), FLinearColor(0.79f,0.47f,0.28f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryLegendZoneB"), FVector(ParkDirectoryX-5.0f,ParkDirectoryY-23.0f,178.0f), FVector(0.13f,0.025f,0.08f), FLinearColor(0.30f,0.48f,0.39f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryLegendZoneC"), FVector(ParkDirectoryX+28.0f,ParkDirectoryY-23.0f,178.0f), FVector(0.13f,0.025f,0.08f), FLinearColor(0.28f,0.44f,0.57f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryNorthArrowStem"), FVector(ParkDirectoryX+48.0f,ParkDirectoryY-23.0f,248.0f), FVector(0.025f,0.025f,0.16f), FLinearColor(0.16f,0.25f,0.27f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryNorthArrowHead"), FVector(ParkDirectoryX+48.0f,ParkDirectoryY-23.0f,261.0f), FVector(0.08f,0.025f,0.07f), FLinearColor(0.79f,0.47f,0.28f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryEntryMarker"), FVector(ParkDirectoryX-42.0f,ParkDirectoryY-23.0f,199.0f), FVector(0.07f,0.025f,0.07f), FLinearColor(0.28f,0.44f,0.57f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryEntryTick"), FVector(ParkDirectoryX-42.0f,ParkDirectoryY-23.0f,188.0f), FVector(0.025f,0.025f,0.10f), FLinearColor(0.28f,0.44f,0.57f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryCanopy"), FVector(ParkDirectoryX,ParkDirectoryY+4.0f,296.0f), FVector(1.22f,0.72f,0.09f), FLinearColor(0.24f,0.34f,0.35f), false);
    AddPrimitive(CubeMesh, TEXT("ParkDirectoryCanopyTrim"), FVector(ParkDirectoryX,ParkDirectoryY-28.0f,286.0f), FVector(1.12f,0.035f,0.045f), FLinearColor(0.67f,0.75f,0.69f), false);
    for (int32 CanopySide = -1; CanopySide <= 1; CanopySide += 2)
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkDirectoryCanopyBrace_%d"), CanopySide), FVector(ParkDirectoryX+CanopySide*42.0f,ParkDirectoryY-1.0f,270.0f), FVector(0.035f,0.035f,0.48f), FLinearColor(0.34f,0.43f,0.43f), false);
    // Short reflective path bollards define the promenade edge without narrowing the 4.6 m walking strip.
    for (int32 Marker = 0; Marker < 8; ++Marker)
    {
        const float Y = 4700.0f + Marker * 500.0f;
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            const float X = Side * 255.0f;
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("ParkPromenadeBollardPost_%02d_%d"), Marker + 1, Side), FVector(X,Y,38.0f), FVector(0.09f,0.09f,0.76f), FLinearColor(0.25f,0.30f,0.31f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPromenadeBollardReflector_%02d_%d"), Marker + 1, Side), FVector(X,Y,60.0f), FVector(0.17f,0.17f,0.12f), FLinearColor(0.88f,0.73f,0.39f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPromenadeBollardCap_%02d_%d"), Marker + 1, Side), FVector(X,Y,77.0f), FVector(0.22f,0.22f,0.08f), FLinearColor(0.31f,0.37f,0.38f), false);
        }
    }
    // Coloured water surface is non-colliding; the wide sandy floor remains walkable.
    // Split non-colliding water around the boulevard's complete local Y footprint (±370).
    // This prevents the large blue plane from being painter-sorted over road/crosswalk surfaces.
    AddPrimitive(CubeMesh, TEXT("CoastalWaterSouth"), FVector(1840.0f, -385.0f, 26.0f),
        FVector(14.0f, 0.30f, 0.012f), Water, false);
    AddPrimitive(CubeMesh, TEXT("CoastalWaterNorth"), FVector(1840.0f, 1285.0f, 26.0f),
        FVector(14.0f, 18.30f, 0.012f), Water, false);
    for(int32 WaterBand=0;WaterBand<4;++WaterBand)
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("CoastalWaterGlintBand_%02d"),WaterBand+1),FVector(1840.0f,760.0f+WaterBand*90.0f,28.0f),FVector(6.5f,0.07f,0.008f),FLinearColor(0.12f+WaterBand*0.015f,0.38f+WaterBand*0.02f,0.47f+WaterBand*0.02f),false);
    AddPrimitive(CubeMesh, TEXT("BeachBoardwalk"), FVector(1380.0f, 700.0f, 39.0f),
        FVector(7.0f, 4.0f, 0.12f), Trunk);

    // Simple low-rise building masses for scale and pathing tests.
    const FVector BuildingLocations[] = {
        FVector(250.0f, 650.0f, 135.0f), FVector(690.0f, 650.0f, 165.0f),
        FVector(1080.0f, 650.0f, 120.0f), FVector(250.0f, -650.0f, 150.0f),
        FVector(720.0f, -650.0f, 115.0f), FVector(1110.0f, -650.0f, 175.0f)
    };
    const FVector BuildingScales[] = {
        FVector(2.0f, 1.7f, 2.2f), FVector(2.8f, 1.8f, 2.8f),
        FVector(1.8f, 2.0f, 1.9f), FVector(2.2f, 1.6f, 2.5f),
        FVector(2.6f, 1.7f, 1.8f), FVector(2.0f, 1.9f, 3.0f)
    };
    const FLinearColor BuildingColors[] = {
        FLinearColor(0.48f, 0.34f, 0.23f), FLinearColor(0.36f, 0.39f, 0.42f),
        FLinearColor(0.57f, 0.48f, 0.34f), FLinearColor(0.37f, 0.45f, 0.44f),
        FLinearColor(0.48f, 0.40f, 0.32f), FLinearColor(0.42f, 0.43f, 0.47f)
    };
    for (int32 Index = 0; Index < 6; ++Index)
    {
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("BlockoutBuilding_%02d"), Index + 1),
            BuildingLocations[Index], BuildingScales[Index], BuildingColors[Index]);
        const float Outward = BuildingLocations[Index].Y >= 0.0f ? -1.0f : 1.0f;
        const float FrontY = BuildingLocations[Index].Y + Outward * BuildingScales[Index].Y * 25.0f;
        AddFacadeDoor(FString::Printf(TEXT("BlockoutBuildingDoor_%02d"), Index + 1), BuildingLocations[Index].X, FrontY, 82.0f, 66.0f, 150.0f, Outward, FLinearColor(0.35f,0.27f,0.21f));
        AddFurnishedRoom(100 + Index, 0, BuildingLocations[Index], BuildingScales[Index].X * 82.0f, BuildingScales[Index].Y * 82.0f, 8.0f, true, false);
    }

    // Numbered wayfinding blades at one clear corner of each principal east-west junction.
    const float SignStreetYs[] = { -11350.0f, -8450.0f, -5600.0f, -4600.0f, -1800.0f, 1450.0f, 4200.0f, 4800.0f };
    const TCHAR* WayfindingSegments[10] = { TEXT("abcdef"), TEXT("bc"), TEXT("abged"), TEXT("abgcd"), TEXT("fgbc"), TEXT("afgcd"), TEXT("afgecd"), TEXT("abc"), TEXT("abcdefg"), TEXT("abfgcd") };
    for (int32 Row = 0; Row < UE_ARRAY_COUNT(SignStreetYs); ++Row)
    {
        const float SignX = -3850.0f, SignY = SignStreetYs[Row] + 300.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("WayfindingPost_%02d"), Row + 1),
            FVector(SignX, SignY, 175.0f), FVector(0.18f, 0.18f, 3.50f), FLinearColor(0.24f, 0.29f, 0.31f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("WayfindingBlade_%02d"), Row + 1),
            FVector(SignX, SignY, 270.0f), FVector(1.12f, 0.14f, 0.54f), FLinearColor(0.16f, 0.27f, 0.32f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("WayfindingBladeTopTrim_%02d"), Row + 1), FVector(SignX,SignY-8.0f,296.0f), FVector(1.04f,0.025f,0.035f), FLinearColor(0.69f,0.76f,0.72f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("WayfindingBladeBottomTrim_%02d"), Row + 1), FVector(SignX,SignY-8.0f,244.0f), FVector(1.04f,0.025f,0.025f), FLinearColor(0.12f,0.19f,0.23f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("WayfindingBladeHeader_%02d"), Row + 1), FVector(SignX,SignY-8.0f,291.0f), FVector(0.44f,0.025f,0.055f), FLinearColor(0.25f,0.49f,0.48f), false);
        for (int32 SignSide = -1; SignSide <= 1; SignSide += 2)
            for (int32 SignLevel = -1; SignLevel <= 1; SignLevel += 2)
                AddPrimitive(SphereMesh, *FString::Printf(TEXT("WayfindingBladeFastener_%02d_%d_%d"), Row + 1, SignSide, SignLevel), FVector(SignX+SignSide*51.0f,SignY-9.0f,270.0f+SignLevel*20.0f), FVector(0.035f,0.025f,0.035f), FLinearColor(0.77f,0.78f,0.72f), false);
        const int32 Digits[2] = { (Row + 1) / 10, (Row + 1) % 10 };
        for (int32 DigitIndex = 0; DigitIndex < 2; ++DigitIndex)
        {
            const int32 Digit = Digits[DigitIndex];
            const TCHAR* Segments = WayfindingSegments[Digit];
            const float DigitX = SignX + (DigitIndex == 0 ? -13.0f : 13.0f);
            for (int32 SegmentIndex = 0; Segments[SegmentIndex] != TEXT('\0'); ++SegmentIndex)
            {
                const TCHAR Segment = Segments[SegmentIndex];
                const bool bHorizontal = Segment == TEXT('a') || Segment == TEXT('d') || Segment == TEXT('g');
                const bool bUpper = Segment == TEXT('f') || Segment == TEXT('b');
                FVector SegmentLocation(DigitX, SignY - 8.0f, 270.0f);
                FVector SegmentScale;
                if (bHorizontal)
                {
                    SegmentLocation.Z += Segment == TEXT('a') ? 9.0f : (Segment == TEXT('d') ? -9.0f : 0.0f);
                    SegmentScale = FVector(0.08f, 0.03f, 0.02f);
                }
                else
                {
                    SegmentLocation.X += (Segment == TEXT('f') || Segment == TEXT('e') ? -3.5f : 3.5f);
                    SegmentLocation.Z += bUpper ? 4.5f : -4.5f;
                    SegmentScale = FVector(0.02f, 0.03f, 0.07f);
                }
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("WayfindingDigit_%02d_%d_%d"), Row + 1, DigitIndex + 1, SegmentIndex + 1),
                    SegmentLocation, SegmentScale, FLinearColor(0.88f, 0.82f, 0.65f), false);
            }
        }
    }

    // Zebra crossings span the main boulevard and protected cycle tracks at real grid junctions.
    const float BoulevardCrossingXs[] = { -800.0f, 1000.0f, 2800.0f };
    for (int32 CrossingIndex = 0; CrossingIndex < UE_ARRAY_COUNT(BoulevardCrossingXs); ++CrossingIndex)
    {
        const float X = BoulevardCrossingXs[CrossingIndex];
        for (int32 Stripe = -3; Stripe <= 3; ++Stripe)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardCrosswalk_%02d_%02d"), CrossingIndex + 1, Stripe + 4),
                FVector(X + Stripe * 42.0f, 0.0f, 38.0f), FVector(0.08f, 6.80f, 0.04f), White, false);
        for (int32 Side = -1; Side <= 1; Side += 2)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("Boulevard_StopBar_%02d_%d"), CrossingIndex + 1, Side), FVector(X + Side * 150.0f, 0.0f, 38.0f), FVector(0.08f, 6.6f, 0.04f), White, false);
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardTactilePad_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X, Side * 370.0f, 48.0f), FVector(0.48f, 0.12f, 0.04f), FLinearColor(0.66f, 0.56f, 0.36f), false);
            for (int32 Groove = -2; Groove <= 2; ++Groove)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardTactileGroove_%02d_%d_%d"), CrossingIndex + 1, Side, Groove + 3),
                    FVector(X + Groove * 8.0f, Side * 370.0f, 51.0f), FVector(0.02f, 0.08f, 0.02f), FLinearColor(0.53f, 0.49f, 0.39f), false);
            for (int32 Column = -2; Column <= 2; ++Column)
                for (int32 Row = -1; Row <= 1; ++Row)
                    AddPrimitive(SphereMesh, *FString::Printf(TEXT("BoulevardTactileDot_%02d_%d_%d_%d"), CrossingIndex + 1, Side, Column + 3, Row + 2),
                        FVector(X + Column * 8.0f, Side * 370.0f + Row * 3.0f, 54.0f), FVector(0.03f, 0.03f, 0.03f), FLinearColor(0.55f, 0.47f, 0.32f), false);
        }
    }

    // Green cycle crossing panels where protected tracks pass through each zebra crossing.
    for (int32 CrossingIndex = 0; CrossingIndex < UE_ARRAY_COUNT(BoulevardCrossingXs); ++CrossingIndex)
    {
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float X = BoulevardCrossingXs[CrossingIndex], Y = Side * 248.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CycleTrackCrossingGreen_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X, Y, 40.0f), FVector(1.16f, 1.08f, 0.04f), FLinearColor(0.19f, 0.46f, 0.36f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CycleTrackCrossingEdgeL_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X - 58.0f, Y, 42.0f), FVector(0.04f, 1.08f, 0.02f), FLinearColor(0.89f, 0.91f, 0.86f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CycleTrackCrossingEdgeR_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X + 58.0f, Y, 42.0f), FVector(0.04f, 1.08f, 0.02f), FLinearColor(0.89f, 0.91f, 0.86f), false);
        }
    }

    // A collision-free green panel makes the protected cycle lane legible across the X=1000 zebra crossing.
    for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
    {
        const int32 Side = SideIndex == 0 ? -1 : 1;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardCycleTrackJunctionPanel_%d"), Side),
            FVector(1000.0f, Side * 245.0f, 35.0f), FVector(3.2f, 0.90f, 0.04f),
            FLinearColor(0.12f, 0.40f, 0.29f), false);
    }

    // Static traffic lights at the three real boulevard/grid junctions, mirrored on both sidewalks.
    const float SignalCrossingXs[] = { -800.0f, 1000.0f, 2800.0f };
    for (int32 CrossingIndex = 0; CrossingIndex < UE_ARRAY_COUNT(SignalCrossingXs); ++CrossingIndex)
    {
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float X = SignalCrossingXs[CrossingIndex] + 260.0f, Y = Side * 430.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardSignalPole_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X, Y, 210.0f), FVector(0.22f, 0.22f, 4.20f), FLinearColor(0.20f, 0.25f, 0.27f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardSignalArm_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X - 42.0f, Y, 380.0f), FVector(0.84f, 0.28f, 0.24f), FLinearColor(0.20f, 0.25f, 0.27f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardSignalHousing_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X - 76.0f, Y, 318.0f), FVector(0.44f, 0.48f, 1.54f), FLinearColor(0.15f, 0.19f, 0.21f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardSignalRedLens_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X - 76.0f, Y - Side * 27.0f, 366.0f), FVector(0.28f, 0.06f, 0.28f), FLinearColor(0.64f, 0.27f, 0.24f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardSignalAmberLens_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X - 76.0f, Y - Side * 27.0f, 318.0f), FVector(0.28f, 0.06f, 0.28f), FLinearColor(0.74f, 0.57f, 0.26f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardSignalGreenLens_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X - 76.0f, Y - Side * 27.0f, 270.0f), FVector(0.28f, 0.06f, 0.28f), FLinearColor(0.30f, 0.54f, 0.36f), false);
            // Static pedestrian signal and push-button plate beside the traffic-light housing.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("PedestrianSignalHousing_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X + 50.0f, Y - Side * 22.0f, 332.0f), FVector(0.42f, 0.08f, 0.76f), FLinearColor(0.15f, 0.19f, 0.21f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("PedestrianSignalHead_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X + 50.0f, Y - Side * 28.0f, 350.0f), FVector(0.15f, 0.06f, 0.15f), FLinearColor(0.90f, 0.90f, 0.86f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("PedestrianSignalBody_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X + 50.0f, Y - Side * 28.0f, 327.0f), FVector(0.10f, 0.06f, 0.34f), FLinearColor(0.90f, 0.90f, 0.86f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("PedestrianSignalLegL_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X + 42.0f, Y - Side * 28.0f, 306.0f), FVector(0.08f, 0.06f, 0.24f), FLinearColor(0.90f, 0.90f, 0.86f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("PedestrianSignalLegR_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X + 58.0f, Y - Side * 28.0f, 306.0f), FVector(0.08f, 0.06f, 0.24f), FLinearColor(0.90f, 0.90f, 0.86f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("PedestrianCrossingButton_%02d_%d"), CrossingIndex + 1, Side),
                FVector(X + 50.0f, Y - Side * 28.0f, 294.0f), FVector(0.23f, 0.06f, 0.07f), FLinearColor(0.83f, 0.66f, 0.29f), false);

        }
    }

    // Static boulevard lamps; five pairs centered on the outer sidewalk strip between street crossings.
    const float AvenueLampXs[] = { -1450.0f, -1100.0f, 0.0f, 1600.0f, 2300.0f };
    for (int32 LampIndex = 0; LampIndex < UE_ARRAY_COUNT(AvenueLampXs); ++LampIndex)
    {
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float X = AvenueLampXs[LampIndex], Y = Side * 468.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardLampBase_%02d_%d"), LampIndex + 1, Side), FVector(X, Y, 48.0f), FVector(0.38f, 0.38f, 0.20f), FLinearColor(0.26f, 0.29f, 0.30f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardLampPole_%02d_%d"), LampIndex + 1, Side), FVector(X, Y, 300.0f), FVector(0.22f, 0.22f, 5.38f), FLinearColor(0.22f, 0.26f, 0.28f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardLampArm_%02d_%d"), LampIndex + 1, Side), FVector(X, Y - Side * 38.0f, 545.0f), FVector(0.20f, 0.96f, 0.16f), FLinearColor(0.22f, 0.26f, 0.28f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardLampHead_%02d_%d"), LampIndex + 1, Side), FVector(X, Y - Side * 78.0f, 544.0f), FVector(0.62f, 0.54f, 0.20f), FLinearColor(0.87f, 0.79f, 0.57f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardLampLens_%02d_%d"), LampIndex + 1, Side), FVector(X, Y - Side * 78.0f, 531.0f), FVector(0.48f, 0.42f, 0.06f), FLinearColor(0.94f, 0.87f, 0.68f), false);
            for (int32 Bolt = -1; Bolt <= 1; Bolt += 2)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardLampBaseBolt_%02d_%d_%d"), LampIndex + 1, Side, Bolt), FVector(X + Bolt * 12.0f, Y, 64.0f), FVector(0.04f,0.07f,0.04f), FLinearColor(0.78f,0.71f,0.48f), false);
            AddNightLight(*FString::Printf(TEXT("BoulevardNightLight_%02d_%d"), LampIndex + 1, Side), FVector(X * 3.2f, (Y - Side * 78.0f) * 5.0f, 510.0f), 4200.0f, 1150.0f);
        }
    }

    // Sidewalk pockets with low planters, small trees and benches, mirrored along the boulevard.
    const float BoulevardPocketXs[] = { -1850.0f, -1500.0f, 0.0f, 1800.0f };
    for (int32 PocketIndex = 0; PocketIndex < UE_ARRAY_COUNT(BoulevardPocketXs); ++PocketIndex)
    {
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float X = BoulevardPocketXs[PocketIndex], Y = Side * 468.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardPlanterWall_%02d_%d"), PocketIndex + 1, Side),
                FVector(X, Y, 44.0f), FVector(3.30f, 0.82f, 0.18f), FLinearColor(0.47f, 0.46f, 0.42f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardPlanterSoil_%02d_%d"), PocketIndex + 1, Side),
                FVector(X, Y, 55.0f), FVector(2.80f, 0.54f, 0.12f), FLinearColor(0.29f, 0.45f, 0.28f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardTreeTrunk_%02d_%d"), PocketIndex + 1, Side),
                FVector(X, Y, 115.0f), FVector(0.24f, 0.24f, 1.12f), FLinearColor(0.38f, 0.27f, 0.18f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BoulevardTreeCanopy_%02d_%d"), PocketIndex + 1, Side),
                FVector(X, Y, 203.0f), FVector(1.38f, 1.38f, 1.32f), FLinearColor(0.24f, 0.47f, 0.28f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BoulevardTreeCanopyHighlight_%02d_%d"), PocketIndex + 1, Side),
                FVector(X - 34.0f, Y - 18.0f, 214.0f), FVector(0.74f, 0.70f, 0.72f), FLinearColor(0.29f, 0.54f, 0.31f), false);
            const float BenchX = X + 215.0f, BenchY = Y - Side * 92.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardBenchFrame_%02d_%d"), PocketIndex + 1, Side),
                FVector(BenchX, BenchY, 34.0f), FVector(1.50f, 0.36f, 0.14f), FLinearColor(0.29f, 0.20f, 0.13f), false);
            const float BenchLegOffsets[] = { -58.0f, 58.0f };
            for (int32 LegIndex = 0; LegIndex < UE_ARRAY_COUNT(BenchLegOffsets); ++LegIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardBenchMetalLeg_%02d_%d_%d"), PocketIndex + 1, Side, LegIndex + 1),
                    FVector(BenchX + BenchLegOffsets[LegIndex], BenchY, 20.0f), FVector(0.12f, 0.30f, 0.40f), FLinearColor(0.22f, 0.26f, 0.28f), false);
            const float BenchSlatOffsets[] = { -18.0f, -6.0f, 6.0f, 18.0f };
            for (int32 SlatIndex = 0; SlatIndex < UE_ARRAY_COUNT(BenchSlatOffsets); ++SlatIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardBenchSeatSlat_%02d_%d_%d"), PocketIndex + 1, Side, SlatIndex + 1),
                    FVector(BenchX, BenchY + BenchSlatOffsets[SlatIndex], 49.0f), FVector(1.40f, 0.03f, 0.03f), FLinearColor(0.64f, 0.50f, 0.34f), false);
            for (int32 Bolt = -1; Bolt <= 1; Bolt += 2)
                AddPrimitive(SphereMesh, *FString::Printf(TEXT("BoulevardBenchSeatBolt_%02d_%d_%d"), PocketIndex + 1, Side, Bolt), FVector(BenchX + Bolt * 58.0f, BenchY - 2.0f, 51.0f), FVector(0.03f,0.03f,0.02f), FLinearColor(0.82f,0.72f,0.47f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardBenchBackrest_%02d_%d"), PocketIndex + 1, Side),
                FVector(BenchX, BenchY + Side * 24.0f, 100.0f), FVector(1.44f, 0.09f, 0.58f), FLinearColor(0.38f, 0.27f, 0.18f), false);
            const float BenchArmOffsets[] = { -78.0f, 78.0f };
            for (int32 ArmIndex = 0; ArmIndex < UE_ARRAY_COUNT(BenchArmOffsets); ++ArmIndex)
            {
                const float ArmX = BenchX + BenchArmOffsets[ArmIndex];
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardBenchArmSupport_%02d_%d_%d"), PocketIndex + 1, Side, ArmIndex + 1),
                    FVector(ArmX, BenchY, 69.0f), FVector(0.10f, 0.38f, 0.10f), FLinearColor(0.22f, 0.26f, 0.28f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardBenchArmrest_%02d_%d_%d"), PocketIndex + 1, Side, ArmIndex + 1),
                    FVector(ArmX, BenchY, 76.0f), FVector(0.28f, 0.43f, 0.06f), FLinearColor(0.50f, 0.38f, 0.27f), false);
            }
        }
    }

    // Street furniture placed beside each boulevard planter: trash bin and inverted-U bicycle rack.
    for (int32 PocketIndex = 0; PocketIndex < UE_ARRAY_COUNT(BoulevardPocketXs); ++PocketIndex)
    {
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float X = BoulevardPocketXs[PocketIndex], Y = Side * 468.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardTrashBin_%02d_%d"), PocketIndex + 1, Side),
                FVector(X + 340.0f, Y, 62.0f), FVector(0.54f, 0.48f, 0.58f), FLinearColor(0.28f, 0.34f, 0.35f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardTrashLid_%02d_%d"), PocketIndex + 1, Side),
                FVector(X + 340.0f, Y, 94.0f), FVector(0.60f, 0.52f, 0.08f), FLinearColor(0.38f, 0.45f, 0.46f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardRackFoot_%02d_%d"), PocketIndex + 1, Side),
                FVector(X - 350.0f, Y, 48.0f), FVector(0.16f, 0.54f, 0.44f), FLinearColor(0.30f, 0.38f, 0.38f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardRackLoopLeft_%02d_%d"), PocketIndex + 1, Side),
                FVector(X - 350.0f, Y - Side * 25.0f, 85.0f), FVector(0.14f, 0.08f, 0.66f), FLinearColor(0.34f, 0.43f, 0.44f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardRackLoopRight_%02d_%d"), PocketIndex + 1, Side),
                FVector(X - 350.0f, Y + Side * 25.0f, 85.0f), FVector(0.14f, 0.08f, 0.66f), FLinearColor(0.34f, 0.43f, 0.44f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BoulevardRackTop_%02d_%d"), PocketIndex + 1, Side),
                FVector(X - 350.0f, Y, 117.0f), FVector(0.14f, 0.56f, 0.08f), FLinearColor(0.34f, 0.43f, 0.44f), false);
        }
    }

    // Four compact bus shelters along boulevard sidewalks, placed between existing lamp and planter clusters.
    const float BusShelterXs[] = { -4900.0f, 4900.0f };
    for (int32 StopIndex = 0; StopIndex < UE_ARRAY_COUNT(BusShelterXs); ++StopIndex)
    {
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float X = BusShelterXs[StopIndex], Y = Side * 430.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterRoof_%02d_%d"), StopIndex + 1, Side),
                FVector(X, Y, 250.0f), FVector(3.60f, 1.18f, 0.18f), FLinearColor(0.22f, 0.28f, 0.30f), false);
            // Compact fascia end caps finish the two short canopy edges without changing the roof footprint.
            for (int32 FasciaIndex = 0; FasciaIndex < 2; ++FasciaIndex)
            {
                const float FasciaX = X + (FasciaIndex == 0 ? -176.0f : 176.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterRoofFascia_%02d_%d_%d"), StopIndex + 1, Side, FasciaIndex + 1),
                    FVector(FasciaX, Y, 242.0f), FVector(0.08f, 1.06f, 0.16f), FLinearColor(0.32f, 0.39f, 0.40f), false);
            }

            // Static roof-edge gutters and slim downpipes, contained within the canopy outline.
            for (int32 GutterSide = 0; GutterSide < 2; ++GutterSide)
            {
                const float GutterY = Y + (GutterSide == 0 ? -55.0f : 55.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterGutter_%02d_%d_%d"), StopIndex + 1, Side, GutterSide + 1),
                    FVector(X, GutterY, 243.0f), FVector(3.52f, 0.07f, 0.05f), FLinearColor(0.35f, 0.42f, 0.42f), false);
            }
            for (int32 PipeSide = 0; PipeSide < 2; ++PipeSide)
            {
                const float PipeX = X + (PipeSide == 0 ? -174.0f : 174.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterDownpipe_%02d_%d_%d"), StopIndex + 1, Side, PipeSide + 1),
                    FVector(PipeX, Y + Side * 55.0f, 139.0f), FVector(0.04f, 0.04f, 2.06f), FLinearColor(0.40f, 0.46f, 0.46f), false);
                // Tiny static outlet pad on the pavement, contained within the shelter footprint.
                const float PadX = X + (PipeSide == 0 ? -168.0f : 168.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterDownpipeOutletPad_%02d_%d_%d"), StopIndex + 1, Side, PipeSide + 1),
                    FVector(PadX, Y + Side * 50.0f, 3.0f), FVector(0.22f, 0.18f, 0.04f), FLinearColor(0.40f, 0.43f, 0.42f), false);
                // Short outlet extension continues the downpipe onto its pavement pad; static visual only.
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterDownpipeLowerExtension_%02d_%d_%d"), StopIndex + 1, Side, PipeSide + 1),
                    FVector(PipeX, Y + Side * 55.0f, 20.0f), FVector(0.04f, 0.04f, 0.32f), FLinearColor(0.40f, 0.46f, 0.46f), false);
                // Narrow visual retaining bands at three heights; no change to pipe run or footprint.
                const float PipeClampHeights[] = { 54.0f, 136.0f, 218.0f };
                for (int32 ClampIndex = 0; ClampIndex < UE_ARRAY_COUNT(PipeClampHeights); ++ClampIndex)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterDownpipeClamp_%02d_%d_%d_%d"), StopIndex + 1, Side, PipeSide + 1, ClampIndex + 1),
                        FVector(PipeX, Y + Side * 55.0f, PipeClampHeights[ClampIndex]), FVector(0.08f, 0.08f, 0.06f),
                        FLinearColor(0.54f, 0.58f, 0.58f), false);
                // Slim end collars finish the existing downpipe without changing its route.
                const float PipeCollarHeights[] = { 38.0f, 240.0f };
                for (int32 CollarIndex = 0; CollarIndex < UE_ARRAY_COUNT(PipeCollarHeights); ++CollarIndex)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterDownpipeEndCollar_%02d_%d_%d_%d"), StopIndex + 1, Side, PipeSide + 1, CollarIndex + 1),
                        FVector(PipeX, Y + Side * 55.0f, PipeCollarHeights[CollarIndex]), FVector(0.09f, 0.09f, 0.04f),
                        FLinearColor(0.63f, 0.67f, 0.67f), false);
            }

            // Two slim underside purlins reinforce the canopy visually, clear of the central fixture and diagonal braces.
            for (int32 PurlinIndex = 0; PurlinIndex < 2; ++PurlinIndex)
            {
                const float PurlinX = X + (PurlinIndex == 0 ? -100.0f : 100.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterCanopyPurlin_%02d_%d_%d"), StopIndex + 1, Side, PurlinIndex + 1),
                    FVector(PurlinX, Y, 236.0f), FVector(0.08f, 0.96f, 0.08f), FLinearColor(0.29f, 0.36f, 0.37f), false);
            }

            // Static visual ceiling fixture and diffuser, mounted beneath the canopy.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterCeilingLightBody_%02d_%d"), StopIndex + 1, Side),
                FVector(X, Y, 240.0f), FVector(0.34f, 0.24f, 0.04f), FLinearColor(0.15f, 0.22f, 0.24f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterCeilingLightDiffuser_%02d_%d"), StopIndex + 1, Side),
                FVector(X, Y, 237.0f), FVector(0.24f, 0.14f, 0.02f), FLinearColor(0.89f, 0.86f, 0.74f), false);
            AddNightLight(*FString::Printf(TEXT("BusShelterNightLight_%02d_%d"), StopIndex + 1, Side), FVector(X * 3.2f, Y * 5.0f, 225.0f), 1800.0f, 480.0f);

            // Compact solar panels and cell dividers mounted flat within the roof outline.
            for (int32 PanelIndex = 0; PanelIndex < 2; ++PanelIndex)
            {
                const float PanelX = X + (PanelIndex == 0 ? -44.0f : 44.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterSolarPanel_%02d_%d_%d"), StopIndex + 1, Side, PanelIndex + 1),
                    FVector(PanelX, Y, 262.0f), FVector(0.72f, 0.42f, 0.04f), FLinearColor(0.16f, 0.27f, 0.33f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterSolarDividerLong_%02d_%d_%d"), StopIndex + 1, Side, PanelIndex + 1),
                    FVector(PanelX, Y, 265.0f), FVector(0.04f, 0.40f, 0.02f), FLinearColor(0.55f, 0.66f, 0.67f), false);
                for (int32 Cell = 0; Cell < 2; ++Cell)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterSolarDividerCross_%02d_%d_%d_%d"), StopIndex + 1, Side, PanelIndex + 1, Cell + 1),
                        FVector(PanelX + (Cell == 0 ? -24.0f : 24.0f), Y, 265.0f), FVector(0.44f, 0.03f, 0.02f), FLinearColor(0.55f, 0.66f, 0.67f), false);
                // Fine perimeter rails finish the solar module without extending beyond its footprint.
                for (int32 RailSide = 0; RailSide < 2; ++RailSide)
                {
                    const float RailOffset = RailSide == 0 ? -1.0f : 1.0f;
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterSolarFrameLong_%02d_%d_%d_%d"), StopIndex + 1, Side, PanelIndex + 1, RailSide + 1),
                        FVector(PanelX, Y + RailOffset * 19.0f, 265.0f), FVector(0.72f, 0.03f, 0.02f), FLinearColor(0.65f, 0.72f, 0.72f), false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterSolarFrameShort_%02d_%d_%d_%d"), StopIndex + 1, Side, PanelIndex + 1, RailSide + 1),
                        FVector(PanelX + RailOffset * 34.0f, Y, 265.0f), FVector(0.03f, 0.38f, 0.02f), FLinearColor(0.65f, 0.72f, 0.72f), false);
                }
            }

            for (int32 PostIndex = 0; PostIndex < 2; ++PostIndex)
            {
                const float PostX = X + (PostIndex == 0 ? -162.0f : 162.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterPost_%02d_%d_%d"), StopIndex + 1, Side, PostIndex + 1),
                    FVector(PostX, Y, 126.0f), FVector(0.18f, 0.18f, 2.32f), FLinearColor(0.26f, 0.34f, 0.36f), false);
                // Low visual anchoring plate, flush with the sidewalk and contained within the post footprint envelope.
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterPostBase_%02d_%d_%d"), StopIndex + 1, Side, PostIndex + 1),
                    FVector(PostX, Y, 8.0f), FVector(0.30f, 0.30f, 0.16f), FLinearColor(0.35f, 0.40f, 0.41f), false);
                // Four small decorative bolt heads on each post base plate, inset from its edges.
                for (int32 BoltXIndex = 0; BoltXIndex < 2; ++BoltXIndex)
                    for (int32 BoltYIndex = 0; BoltYIndex < 2; ++BoltYIndex)
                    {
                        const float BoltOffsetX = BoltXIndex == 0 ? -9.0f : 9.0f;
                        const float BoltOffsetY = BoltYIndex == 0 ? -9.0f : 9.0f;
                        AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterPostBaseBolt_%02d_%d_%d_%d_%d"), StopIndex + 1, Side, PostIndex + 1, BoltXIndex + 1, BoltYIndex + 1),
                            FVector(PostX + BoltOffsetX, Y + BoltOffsetY, 17.0f), FVector(0.04f, 0.04f, 0.02f),
                            FLinearColor(0.75f, 0.77f, 0.75f), false);
                    }
                // Two slim high-contrast visual bands on the street-facing face, within post width.
                const float PostMarkerHeights[] = { 88.0f, 106.0f };
                for (int32 MarkerIndex = 0; MarkerIndex < UE_ARRAY_COUNT(PostMarkerHeights); ++MarkerIndex)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterPostVisualBand_%02d_%d_%d_%d"), StopIndex + 1, Side, PostIndex + 1, MarkerIndex + 1),
                        FVector(PostX, Y + Side * 8.1f, PostMarkerHeights[MarkerIndex]), FVector(0.14f, 0.02f, 0.05f),
                        FLinearColor(0.91f, 0.85f, 0.66f), false);
            }
            // Slim tie beam joins the two support posts just beneath the canopy.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterUpperTieBeam_%02d_%d"), StopIndex + 1, Side),
                FVector(X, Y, 235.0f), FVector(3.24f, 0.14f, 0.10f), FLinearColor(0.26f, 0.34f, 0.36f), false);
            // Small visual splice plates mark each post-to-tie-beam joint, inside the canopy outline.
            for (int32 JointIndex = 0; JointIndex < 2; ++JointIndex)
            {
                const float JointSide = JointIndex == 0 ? -1.0f : 1.0f;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterTieJointPlate_%02d_%d_%d"), StopIndex + 1, Side, JointIndex + 1),
                    FVector(X + JointSide * 158.0f, Y + Side * 8.2f, 235.0f), FVector(0.20f, 0.02f, 0.14f),
                    FLinearColor(0.52f, 0.57f, 0.57f), false);
                // Two tiny decorative rivet heads on each splice plate face.
                const float JointRivetHeights[] = { 232.0f, 238.0f };
                for (int32 RivetIndex = 0; RivetIndex < UE_ARRAY_COUNT(JointRivetHeights); ++RivetIndex)
                    AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusShelterTieJointRivet_%02d_%d_%d_%d"), StopIndex + 1, Side, JointIndex + 1, RivetIndex + 1),
                        FVector(X + JointSide * 158.0f, Y + Side * 9.4f, JointRivetHeights[RivetIndex]), FVector(0.02f, 0.01f, 0.02f),
                        FLinearColor(0.82f, 0.83f, 0.80f), false);
            }
            // Short diagonal visual braces connect post tops to the upper tie beam; static blockout only.
            const float BracePitch = FMath::RadiansToDegrees(FMath::Atan2(17.0f, 32.0f));
            for (int32 BraceIndex = 0; BraceIndex < 2; ++BraceIndex)
            {
                const float BraceSide = BraceIndex == 0 ? -1.0f : 1.0f;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterDiagonalBrace_%02d_%d_%d"), StopIndex + 1, Side, BraceIndex + 1),
                    FVector(X + BraceSide * 146.0f, Y, 228.5f), FVector(0.33f, 0.016f, 0.08f),
                    FLinearColor(0.32f, 0.40f, 0.42f), false,
                    FRotator(BraceSide * BracePitch, 0.0f, 0.0f));
            }
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterGlass_%02d_%d"), StopIndex + 1, Side),
                FVector(X, Y + Side * 48.0f, 150.0f), FVector(3.00f, 0.08f, 1.50f), FLinearColor(0.47f, 0.63f, 0.63f), false);
            // Slim perimeter frame on the glass panel, contained within its existing 300×150 outline.
            const float ShelterGlassEdgeHeights[] = { 80.0f, 220.0f };
            for (int32 EdgeIndex = 0; EdgeIndex < UE_ARRAY_COUNT(ShelterGlassEdgeHeights); ++EdgeIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterGlassFrameHorizontal_%02d_%d_%d"), StopIndex + 1, Side, EdgeIndex + 1),
                    FVector(X, Y + Side * 52.0f, ShelterGlassEdgeHeights[EdgeIndex]), FVector(2.92f, 0.05f, 0.08f),
                    FLinearColor(0.32f, 0.40f, 0.41f), false);
            for (int32 EdgeIndex = 0; EdgeIndex < 2; ++EdgeIndex)
            {
                const float EdgeX = X + (EdgeIndex == 0 ? -146.0f : 146.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterGlassFrameVertical_%02d_%d_%d"), StopIndex + 1, Side, EdgeIndex + 1),
                    FVector(EdgeX, Y + Side * 52.0f, 150.0f), FVector(0.08f, 0.05f, 1.42f),
                    FLinearColor(0.32f, 0.40f, 0.41f), false);
            }

            // High-contrast visual safety bands on the glazing, clear of the route diagram above.
            const float ShelterGlassSafetyBands[] = { 112.0f, 128.0f };
            for (int32 BandIndex = 0; BandIndex < UE_ARRAY_COUNT(ShelterGlassSafetyBands); ++BandIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterGlassSafetyBand_%02d_%d_%d"), StopIndex + 1, Side, BandIndex + 1),
                    FVector(X, Y + Side * 43.0f, ShelterGlassSafetyBands[BandIndex]),
                    FVector(2.20f, 0.04f, 0.05f), FLinearColor(0.91f, 0.85f, 0.66f), false);

            // Color-coded schematic routes and station dots, aligned on the shelter glass.
            const float MapY = Y + Side * 53.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusRouteMapRed_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 20.0f, MapY, 174.0f), FVector(1.26f, 0.04f, 0.04f), FLinearColor(0.84f, 0.40f, 0.31f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusRouteMapBlue_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 20.0f, MapY, 188.0f), FVector(1.26f, 0.04f, 0.04f), FLinearColor(0.31f, 0.53f, 0.65f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusRouteMapYellow_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 20.0f, MapY, 202.0f), FVector(1.26f, 0.04f, 0.04f), FLinearColor(0.84f, 0.68f, 0.31f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusRouteMapInterchange_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 20.0f, MapY, 188.0f), FVector(0.04f, 0.04f, 0.32f), FLinearColor(0.31f, 0.53f, 0.65f), false);
            const float StopOffsets[] = { -78.0f, -42.0f, -20.0f, 12.0f, 38.0f, 78.0f };
            const float StopHeights[] = { 174.0f, 174.0f, 188.0f, 188.0f, 202.0f, 202.0f };
            const FLinearColor StopColors[] = { FLinearColor(0.84f,0.40f,0.31f), FLinearColor(0.84f,0.40f,0.31f), FLinearColor(0.95f,0.90f,0.78f), FLinearColor(0.31f,0.53f,0.65f), FLinearColor(0.84f,0.68f,0.31f), FLinearColor(0.84f,0.68f,0.31f) };
            for (int32 Stop = 0; Stop < UE_ARRAY_COUNT(StopOffsets); ++Stop)
                AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusRouteMapStop_%02d_%d_%02d"), StopIndex + 1, Side, Stop + 1),
                    FVector(X + StopOffsets[Stop], MapY - Side * 2.0f, StopHeights[Stop]), FVector(0.09f, 0.06f, 0.09f), StopColors[Stop], false);
            // Schematic, non-real timetable card on the spare glass beside the route diagram.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusSchematicTimetableFrame_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 120.0f, MapY, 151.0f), FVector(0.48f, 0.05f, 0.96f), FLinearColor(0.20f, 0.28f, 0.31f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusSchematicTimetableCard_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 120.0f, MapY - Side * 3.0f, 151.0f), FVector(0.40f, 0.02f, 0.88f), FLinearColor(0.90f, 0.87f, 0.79f), false);
            const float TimetableRowZ[] = { 114.0f, 132.0f, 150.0f, 168.0f, 186.0f };
            const FLinearColor TimetableRowColors[] = { FLinearColor(0.84f,0.40f,0.31f), FLinearColor(0.31f,0.53f,0.65f), FLinearColor(0.84f,0.68f,0.31f), FLinearColor(0.31f,0.53f,0.65f), FLinearColor(0.84f,0.40f,0.31f) };
            for (int32 Row = 0; Row < UE_ARRAY_COUNT(TimetableRowZ); ++Row)
            {
                AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusSchematicTimetableRouteDot_%02d_%d_%d"), StopIndex + 1, Side, Row + 1),
                    FVector(X + 105.0f, MapY - Side * 5.0f, TimetableRowZ[Row]), FVector(0.07f, 0.04f, 0.07f), TimetableRowColors[Row], false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusSchematicTimetableLine_%02d_%d_%d"), StopIndex + 1, Side, Row + 1),
                    FVector(X + 122.0f, MapY - Side * 5.0f, TimetableRowZ[Row]), FVector(0.22f, 0.02f, 0.03f), FLinearColor(0.32f,0.38f,0.39f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusSchematicTimetableSubline_%02d_%d_%d"), StopIndex + 1, Side, Row + 1),
                    FVector(X + 132.0f, MapY - Side * 5.0f, TimetableRowZ[Row] - 5.0f), FVector(0.08f, 0.02f, 0.02f), FLinearColor(0.54f,0.58f,0.55f), false);
            }
            // Small schematic arrival display beside the route map; deliberately static, not a live timetable.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterArrivalBoardFrame_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 128.0f, MapY, 202.0f), FVector(0.64f,0.05f,0.54f), FLinearColor(0.18f,0.25f,0.28f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterArrivalBoardScreen_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 128.0f, MapY - Side * 3.0f, 202.0f), FVector(0.52f,0.02f,0.40f), FLinearColor(0.08f,0.15f,0.17f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterArrivalBoardRoute_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 128.0f, MapY - Side * 5.0f, 211.0f), FVector(0.28f,0.02f,0.03f), FLinearColor(0.37f,0.72f,0.68f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterArrivalBoardNotice_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 128.0f, MapY - Side * 5.0f, 194.0f), FVector(0.40f,0.02f,0.025f), FLinearColor(0.88f,0.68f,0.36f), false);
            // Tiny directional arrows are illustrative icons only, not service direction or live arrival data.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterArrivalBoardArrowStem_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 128.0f, MapY - Side * 5.0f, 202.0f), FVector(0.12f,0.02f,0.02f), FLinearColor(0.72f,0.80f,0.76f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterArrivalBoardArrowTip_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 121.0f, MapY - Side * 5.0f, 202.0f), FVector(0.04f,0.02f,0.05f), FLinearColor(0.72f,0.80f,0.76f), false);
            // Small bus pictogram is a static icon, not a live vehicle or schedule representation.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterArrivalBoardBusBody_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 144.0f, MapY - Side * 5.0f, 187.0f), FVector(0.13f,0.02f,0.07f), FLinearColor(0.73f,0.80f,0.75f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterArrivalBoardBusWindow_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 144.0f, MapY - Side * 6.0f, 191.0f), FVector(0.075f,0.015f,0.025f), FLinearColor(0.32f,0.55f,0.60f), false);
            for (int32 Wheel = -1; Wheel <= 1; Wheel += 2)
                AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusShelterArrivalBoardBusWheel_%02d_%d_%d"), StopIndex + 1, Side, Wheel),
                    FVector(X - 144.0f + Wheel * 8.0f, MapY - Side * 6.0f, 183.0f), FVector(0.018f,0.018f,0.018f), FLinearColor(0.14f,0.19f,0.20f), false);
            // Tiny corner fasteners and two colored status dots finish the illustrative screen without adding real data.
            for (int32 FastenerX = -1; FastenerX <= 1; FastenerX += 2)
                for (int32 FastenerZ = -1; FastenerZ <= 1; FastenerZ += 2)
                    AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusShelterArrivalBoardFastener_%02d_%d_%d_%d"), StopIndex + 1, Side, FastenerX, FastenerZ),
                        FVector(X - 128.0f + FastenerX * 28.0f, MapY - Side * 6.0f, 202.0f + FastenerZ * 23.0f), FVector(0.035f,0.025f,0.035f), FLinearColor(0.72f,0.76f,0.72f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusShelterArrivalBoardGreenIndicator_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 112.0f, MapY - Side * 6.0f, 218.0f), FVector(0.045f,0.025f,0.045f), FLinearColor(0.34f,0.72f,0.51f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusShelterArrivalBoardAmberIndicator_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 102.0f, MapY - Side * 6.0f, 218.0f), FVector(0.045f,0.025f,0.045f), FLinearColor(0.91f,0.66f,0.34f), false);

            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchFrame_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 22.0f, Y - Side * 25.0f, 86.0f), FVector(1.90f, 0.48f, 0.14f), FLinearColor(0.35f, 0.29f, 0.20f), false);
            // Two slim supports descend from the existing frame to ground, keeping the seat dimensions unchanged.
            const float BenchSupportOffsets[] = { -70.0f, 70.0f };
            for (int32 SupportIndex = 0; SupportIndex < UE_ARRAY_COUNT(BenchSupportOffsets); ++SupportIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchSupport_%02d_%d_%d"), StopIndex + 1, Side, SupportIndex + 1),
                    FVector(X - 22.0f + BenchSupportOffsets[SupportIndex], Y - Side * 25.0f, 49.0f),
                    FVector(0.08f, 0.08f, 0.74f), FLinearColor(0.35f, 0.29f, 0.20f), false);

            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchSeat_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 22.0f, Y - Side * 25.0f, 110.0f), FVector(1.74f, 0.10f, 0.30f), FLinearColor(0.50f, 0.40f, 0.28f), false);
            // Simple bench backrest and two uprights, oriented toward the glazed shelter wall.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchBackrest_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 22.0f, Y - Side * 17.0f, 145.0f), FVector(1.74f, 0.08f, 0.66f), FLinearColor(0.50f, 0.40f, 0.28f), false);
            // Three fine horizontal wood accents across the existing backrest face.
            const float BenchBackSlatHeights[] = { 130.0f, 145.0f, 160.0f };
            for (int32 BackSlatIndex = 0; BackSlatIndex < UE_ARRAY_COUNT(BenchBackSlatHeights); ++BackSlatIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchBackSlat_%02d_%d_%d"), StopIndex + 1, Side, BackSlatIndex + 1),
                    FVector(X - 22.0f, Y - Side * 21.0f, BenchBackSlatHeights[BackSlatIndex]),
                    FVector(1.48f, 0.03f, 0.03f), FLinearColor(0.60f, 0.49f, 0.35f), false);

            const float BenchBackSupportOffsets[] = { -70.0f, 70.0f };
            for (int32 BackSupportIndex = 0; BackSupportIndex < UE_ARRAY_COUNT(BenchBackSupportOffsets); ++BackSupportIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchBackSupport_%02d_%d_%d"), StopIndex + 1, Side, BackSupportIndex + 1),
                    FVector(X - 22.0f + BenchBackSupportOffsets[BackSupportIndex], Y - Side * 17.0f, 123.0f),
                    FVector(0.08f, 0.08f, 0.38f), FLinearColor(0.35f, 0.29f, 0.20f), false);

            // Low armrests at both bench ends; do not extend into the adjacent accessible waiting bay.
            const float BenchArmOffsets[] = { -105.0f, 61.0f };
            for (int32 ArmIndex = 0; ArmIndex < UE_ARRAY_COUNT(BenchArmOffsets); ++ArmIndex)
            {
                const float ArmX = X + BenchArmOffsets[ArmIndex];
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchArmSupport_%02d_%d_%d"), StopIndex + 1, Side, ArmIndex + 1),
                    FVector(ArmX, Y - Side * 25.0f, 126.0f), FVector(0.08f, 0.08f, 0.36f), FLinearColor(0.35f, 0.29f, 0.20f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchArmrest_%02d_%d_%d"), StopIndex + 1, Side, ArmIndex + 1),
                    FVector(ArmX, Y - Side * 25.0f, 144.0f), FVector(0.28f, 0.10f, 0.05f), FLinearColor(0.50f, 0.40f, 0.28f), false);
            }

            // Fine visual seat slats, flush with the existing bench footprint.
            const float BenchSlatOffsets[] = { -54.0f, -18.0f, 18.0f, 54.0f };
            for (int32 SlatIndex = 0; SlatIndex < UE_ARRAY_COUNT(BenchSlatOffsets); ++SlatIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterBenchSlat_%02d_%d_%d"), StopIndex + 1, Side, SlatIndex + 1),
                    FVector(X - 22.0f, Y - Side * 25.0f + BenchSlatOffsets[SlatIndex], 116.0f),
                    FVector(1.04f, 0.03f, 0.02f), FLinearColor(0.60f, 0.49f, 0.35f), false);

            // Clear wheelchair waiting bay beside the bench, with a flat visual placeholder pictogram.
            // Short visual paving approach connects the open side of the shelter to the marked waiting bay.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterApproachPaving_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 112.0f, Y - Side * 68.0f, 3.0f), FVector(0.58f, 0.70f, 0.04f), FLinearColor(0.51f, 0.50f, 0.45f), false);
            // Thin contrasting edge lines define the approach strip without reducing its clear width.
            for (int32 EdgeIndex = 0; EdgeIndex < 2; ++EdgeIndex)
            {
                const float ApproachEdgeX = X + (EdgeIndex == 0 ? 84.0f : 140.0f);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterApproachEdge_%02d_%d_%d"), StopIndex + 1, Side, EdgeIndex + 1),
                    FVector(ApproachEdgeX, Y - Side * 68.0f, 6.0f), FVector(0.02f, 0.70f, 0.02f),
                    FLinearColor(0.83f, 0.80f, 0.71f), false);
            }

            const float ApproachJointOffsets[] = { 42.0f, 60.0f, 78.0f, 96.0f };
            for (int32 JointIndex = 0; JointIndex < UE_ARRAY_COUNT(ApproachJointOffsets); ++JointIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterApproachJoint_%02d_%d_%d"), StopIndex + 1, Side, JointIndex + 1),
                    FVector(X + 112.0f, Y - Side * ApproachJointOffsets[JointIndex], 6.0f), FVector(0.54f, 0.02f, 0.01f),
                    FLinearColor(0.77f, 0.73f, 0.62f), false);
            // Three shallow transverse tactile-looking bars across the approach strip (visual placeholder only).
            const float ApproachRibOffsets[] = { 48.0f, 68.0f, 88.0f };
            for (int32 RibIndex = 0; RibIndex < UE_ARRAY_COUNT(ApproachRibOffsets); ++RibIndex)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterApproachVisualRib_%02d_%d_%d"), StopIndex + 1, Side, RibIndex + 1),
                    FVector(X + 112.0f, Y - Side * ApproachRibOffsets[RibIndex], 6.0f), FVector(0.48f, 0.04f, 0.02f),
                    FLinearColor(0.71f, 0.68f, 0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusAccessibleWaitingBay_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 112.0f, Y, 41.0f), FVector(0.70f, 0.72f, 0.03f), FLinearColor(0.49f, 0.55f, 0.48f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusAccessibleWheel_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 112.0f, Y - 20.0f, 44.0f), FVector(0.24f, 0.24f, 0.04f), FLinearColor(0.93f, 0.94f, 0.91f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusAccessibleWheelHub_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 112.0f, Y - 20.0f, 46.0f), FVector(0.14f, 0.14f, 0.02f), FLinearColor(0.49f, 0.55f, 0.48f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusAccessibleSeat_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 112.0f, Y + 3.0f, 47.0f), FVector(0.08f, 0.08f, 0.04f), FLinearColor(0.93f, 0.94f, 0.91f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusAccessibleBack_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 112.0f, Y + 16.0f, 57.0f), FVector(0.08f, 0.06f, 0.26f), FLinearColor(0.93f, 0.94f, 0.91f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusAccessibleArm_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 126.0f, Y + 3.0f, 53.0f), FVector(0.24f, 0.06f, 0.04f), FLinearColor(0.93f, 0.94f, 0.91f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusAccessibleFoot_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 123.0f, Y - 12.0f, 48.0f), FVector(0.06f, 0.04f, 0.22f), FLinearColor(0.93f, 0.94f, 0.91f), false);

            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterRouteSign_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 118.0f, Y - Side * 52.0f, 204.0f), FVector(0.66f, 0.12f, 0.64f), FLinearColor(0.16f, 0.27f, 0.32f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterRouteFace_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 118.0f, Y - Side * 56.0f, 205.0f), FVector(0.42f, 0.05f, 0.08f), FLinearColor(0.91f, 0.85f, 0.66f), false);
            // Small bus pictogram at the top of the stop sign, clear of the two-digit number below.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterStopBusIconBody_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 118.0f, Y - Side * 59.0f, 225.0f), FVector(0.23f, 0.02f, 0.13f), FLinearColor(0.20f, 0.27f, 0.29f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterStopBusIconWindow_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 118.0f, Y - Side * 60.0f, 226.0f), FVector(0.13f, 0.01f, 0.05f), FLinearColor(0.91f, 0.85f, 0.66f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusShelterStopBusIconWheelA_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 111.0f, Y - Side * 60.0f, 217.0f), FVector(0.03f, 0.02f, 0.03f), FLinearColor(0.20f, 0.27f, 0.29f), false);
            AddPrimitive(SphereMesh, *FString::Printf(TEXT("BusShelterStopBusIconWheelB_%02d_%d"), StopIndex + 1, Side),
                FVector(X + 125.0f, Y - Side * 60.0f, 217.0f), FVector(0.03f, 0.02f, 0.03f), FLinearColor(0.20f, 0.27f, 0.29f), false);

            // Compact static two-compartment waste bin beside the outer bench end, clear of the accessible bay.
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterWasteBinBody_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 130.0f, Y - Side * 14.0f, 34.0f), FVector(0.30f, 0.28f, 0.64f), FLinearColor(0.24f, 0.29f, 0.28f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterWasteBinGreenLid_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 138.0f, Y - Side * 14.0f, 68.0f), FVector(0.12f, 0.25f, 0.08f), FLinearColor(0.22f, 0.44f, 0.30f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterWasteBinBlueLid_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 122.0f, Y - Side * 14.0f, 68.0f), FVector(0.12f, 0.25f, 0.08f), FLinearColor(0.27f, 0.40f, 0.48f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterWasteBinGreenSlot_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 138.0f, Y - Side * 14.0f, 42.0f), FVector(0.03f, 0.17f, 0.04f), FLinearColor(0.85f, 0.87f, 0.83f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterWasteBinBlueSlot_%02d_%d"), StopIndex + 1, Side),
                FVector(X - 122.0f, Y - Side * 14.0f, 42.0f), FVector(0.03f, 0.17f, 0.04f), FLinearColor(0.85f, 0.87f, 0.83f), false);

            // Distinct two-digit stop number rendered as seven-segment strokes on the route sign.
            const TCHAR* StopDigitSegments[10] = { TEXT("abcdef"), TEXT("bc"), TEXT("abged"), TEXT("abgcd"), TEXT("fgbc"), TEXT("afgcd"), TEXT("afgecd"), TEXT("abc"), TEXT("abcdefg"), TEXT("abfgcd") };
            const int32 StopDigits[2] = { 0, StopIndex + 1 };
            for (int32 DigitIndex = 0; DigitIndex < 2; ++DigitIndex)
            {
                const int32 Digit = StopDigits[DigitIndex];
                const float DigitX = X + 118.0f + (DigitIndex == 0 ? -8.0f : 8.0f);
                const TCHAR* Segments = StopDigitSegments[Digit];
                for (int32 SegmentIndex = 0; Segments[SegmentIndex] != TEXT('\0'); ++SegmentIndex)
                {
                    const TCHAR Segment = Segments[SegmentIndex];
                    const bool bHorizontal = Segment == TEXT('a') || Segment == TEXT('d') || Segment == TEXT('g');
                    const bool bUpper = Segment == TEXT('f') || Segment == TEXT('b');
                    FVector SegmentLocation(DigitX, Y - Side * 59.0f, 205.0f);
                    FVector SegmentScale;
                    if (bHorizontal)
                    {
                        SegmentLocation.Z += Segment == TEXT('a') ? 3.0f : (Segment == TEXT('d') ? -3.0f : 0.0f);
                        SegmentScale = FVector(0.058f, 0.02f, 0.012f);
                    }
                    else
                    {
                        SegmentLocation.X += (Segment == TEXT('f') || Segment == TEXT('e') ? -2.1f : 2.1f);
                        SegmentLocation.Z += bUpper ? 1.5f : -1.5f;
                        SegmentScale = FVector(0.012f, 0.02f, 0.028f);
                    }
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("BusShelterStopNumber_%02d_%d_%d_%d"), StopIndex + 1, Side, DigitIndex + 1, SegmentIndex + 1),
                        SegmentLocation, SegmentScale, FLinearColor(0.20f, 0.27f, 0.29f), false);
                }
            }

        }
    }

    // Tall downtown skyline: oversized tower footprints, crowns and facade bands.
    struct FTowerSpec { float X; float Y; float Height; float Width; float Depth; FLinearColor Color; };
    const FTowerSpec Towers[] = {
        { -200.0f,-1200.0f, 940.0f, 310.0f, 300.0f, FLinearColor(0.25f, 0.38f, 0.46f) },
        {  380.0f,-1350.0f, 1220.0f, 360.0f, 330.0f, FLinearColor(0.30f, 0.34f, 0.42f) },
        {  980.0f,-1200.0f, 1010.0f, 330.0f, 290.0f, FLinearColor(0.34f, 0.40f, 0.36f) },
        { 1650.0f,-1100.0f, 790.0f, 290.0f, 300.0f, FLinearColor(0.27f, 0.40f, 0.48f) }
    };
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Towers); ++Index)
    {
        const FTowerSpec& Tower = Towers[Index];
        const float BaseZ = 25.0f;
        const float Height = Tower.Height * 5.1f;
        const float Width = Tower.Width * 3.0f;
        const float Depth = Tower.Depth * 3.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTower_%02d"), Index + 1),
            FVector(Tower.X, Tower.Y, BaseZ + Height * 0.5f),
            FVector(Width / 100.0f, Depth / 100.0f, Height / 100.0f), Tower.Color);
        const float TowerEntryFrontY = Tower.Y - Depth * 0.5f - 5.0f;
        AddFacadeDoor(FString::Printf(TEXT("GiantTowerDoor_%02d"), Index + 1), Tower.X, TowerEntryFrontY, 90.0f, 92.0f, 180.0f, -1.0f, FLinearColor(0.22f,0.30f,0.34f));
        for (int32 JambSide : { -1, 1 })
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalJamb_%02d_%d"), Index + 1, JambSide),
                FVector(Tower.X + JambSide * 66.0f, TowerEntryFrontY - 8.0f, 115.0f), FVector(0.18f,0.12f,2.30f), FLinearColor(0.61f,0.68f,0.64f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalBase_%02d_%d"), Index + 1, JambSide),
                FVector(Tower.X + JambSide * 66.0f, TowerEntryFrontY - 8.0f, 18.0f), FVector(0.30f,0.14f,0.12f), FLinearColor(0.35f,0.42f,0.41f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalLintel_%02d"), Index + 1),
            FVector(Tower.X,TowerEntryFrontY-8.0f,232.0f),FVector(1.58f,0.14f,0.18f),FLinearColor(0.76f,0.70f,0.56f),false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalCanopy_%02d"), Index + 1),
            FVector(Tower.X,TowerEntryFrontY-37.0f,207.0f),FVector(1.70f,0.66f,0.12f),FLinearColor(0.28f,0.34f,0.36f),false);
        for (int32 BracketSide : { -1, 1 })
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalCanopyBracket_%02d_%d"),Index+1,BracketSide),
                FVector(Tower.X+BracketSide*54.0f,TowerEntryFrontY-30.0f,191.0f),FVector(0.08f,0.28f,0.25f),FLinearColor(0.70f,0.60f,0.42f),false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalSill_%02d"),Index+1),
            FVector(Tower.X,TowerEntryFrontY-8.0f,29.0f),FVector(1.28f,0.14f,0.06f),FLinearColor(0.75f,0.69f,0.54f),false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalAccessPlaque_%02d"),Index+1),
            FVector(Tower.X,TowerEntryFrontY-8.0f,261.0f),FVector(1.76f,0.12f,0.24f),FLinearColor(0.20f,0.28f,0.29f),false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalPlaqueLine_%02d"),Index+1),
            FVector(Tower.X,TowerEntryFrontY-16.0f,261.0f),FVector(1.32f,0.04f,0.03f),FLinearColor(0.72f,0.62f,0.40f),false);
        for (int32 LampSide : { -1, 1 })
        {
            const float LampX = Tower.X + LampSide * 116.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalSconce_%02d_%d"),Index+1,LampSide),
                FVector(LampX,TowerEntryFrontY-8.0f,142.0f),FVector(0.18f,0.10f,0.48f),FLinearColor(0.23f,0.28f,0.28f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalSconceDiffuser_%02d_%d"),Index+1,LampSide),
                FVector(LampX,TowerEntryFrontY-15.0f,142.0f),FVector(0.11f,0.04f,0.30f),FLinearColor(0.84f,0.76f,0.55f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("GiantTowerPortalSconceCap_%02d_%d"),Index+1,LampSide),
                FVector(LampX,TowerEntryFrontY-8.0f,170.0f),FVector(0.24f,0.12f,0.05f),FLinearColor(0.62f,0.53f,0.37f),false);
        }
        for (int32 InteriorFloor=0; InteriorFloor<7; ++InteriorFloor)
            AddFurnishedRoom(4000 + Index, InteriorFloor, FVector(Tower.X,Tower.Y,0.0f), Width*0.76f, Depth*0.72f,
                BaseZ + Height * (InteriorFloor + 0.5f) / 7.0f, false, true, Height / 7.0f);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerCrown_%02d"), Index + 1),
            FVector(Tower.X, Tower.Y, BaseZ + Height + 24.0f),
            FVector(Width * 1.12f / 100.0f, Depth * 1.12f / 100.0f, 0.52f),
            FLinearColor(0.16f, 0.20f, 0.25f), false);
        // Compact rooftop plant details follow the crown top; all remain decorative and non-colliding.
        const float RoofZ = BaseZ + Height + 52.0f;
        const float SolarOffsets[] = { -0.24f, 0.0f, 0.24f };
        for (int32 Panel = 0; Panel < UE_ARRAY_COUNT(SolarOffsets); ++Panel)
        {
            const float PanelX = Tower.X + SolarOffsets[Panel] * Width;
            const float PanelY = Tower.Y - Depth * 0.22f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSolarPanel_%02d_%02d"), Index + 1, Panel + 1),
                FVector(PanelX, PanelY, RoofZ + 7.0f), FVector(Width * 0.13f / 100.0f, Depth * 0.20f / 100.0f, 0.05f), FLinearColor(0.15f,0.25f,0.31f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSolarCells_%02d_%02d"), Index + 1, Panel + 1),
                FVector(PanelX, PanelY, RoofZ + 10.0f), FVector(Width * 0.105f / 100.0f, Depth * 0.15f / 100.0f, 0.02f), FLinearColor(0.39f,0.54f,0.60f), false);
            for (int32 RailSide : { -1, 1 })
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSolarRail_%02d_%02d_%d"), Index + 1, Panel + 1, RailSide),
                    FVector(PanelX, PanelY + RailSide * Depth * 0.09f, RoofZ + 4.0f), FVector(Width * 0.14f / 100.0f,0.02f,0.03f), FLinearColor(0.55f,0.59f,0.56f), false);
        }
        for (int32 HVACSide : { -1, 1 })
        {
            const float UnitX = Tower.X + HVACSide * Width * 0.27f;
            const float UnitY = Tower.Y + Depth * 0.24f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerHVAC_%02d_%d"), Index + 1, HVACSide),
                FVector(UnitX,UnitY,RoofZ+32.0f),FVector(0.86f,0.78f,0.56f),FLinearColor(0.34f,0.38f,0.40f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerHVACCover_%02d_%d"), Index + 1, HVACSide),
                FVector(UnitX,UnitY,RoofZ+62.0f),FVector(0.72f,0.64f,0.04f),FLinearColor(0.53f,0.57f,0.58f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerHVACGrille_%02d_%d"), Index + 1, HVACSide),
                FVector(UnitX,UnitY-Depth*0.035f,RoofZ+29.0f),FVector(0.70f,0.03f,0.44f),FLinearColor(0.19f,0.23f,0.24f),false);
            for (int32 Fin=-2; Fin<=2; ++Fin)
                AddPrimitive(CubeMesh,*FString::Printf(TEXT("TowerHVACGrilleFin_%02d_%d_%d"),Index+1,HVACSide,Fin+3),
                    FVector(UnitX+Fin*12.0f,UnitY-Depth*0.039f,RoofZ+29.0f),FVector(0.03f,0.02f,0.38f),FLinearColor(0.65f,0.68f,0.65f),false);
        }
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("TowerRoofVent_%02d"),Index+1),
            FVector(Tower.X,Tower.Y+Depth*0.03f,RoofZ+24.0f),FVector(0.36f,0.36f,0.42f),FLinearColor(0.44f,0.47f,0.48f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("TowerRoofVentCap_%02d"),Index+1),
            FVector(Tower.X,Tower.Y+Depth*0.03f,RoofZ+48.0f),FVector(0.52f,0.52f,0.05f),FLinearColor(0.31f,0.35f,0.36f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("TowerRoofVentCapEdge_%02d"),Index+1),
            FVector(Tower.X,Tower.Y+Depth*0.03f,RoofZ+51.0f),FVector(0.56f,0.56f,0.03f),FLinearColor(0.24f,0.27f,0.28f),false);
        for (int32 TowerSide : { -1, 1 })
            for (int32 TowerEdge : { -1, 1 })
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerVerticalPilaster_%02d_%d_%d"), Index + 1, TowerSide, TowerEdge),
                    FVector(Tower.X + TowerEdge * (Width * 0.5f - 14.0f), Tower.Y + TowerSide * (Depth * 0.5f + 8.0f), BaseZ + Height * 0.5f),
                    FVector(0.18f, 0.08f, Height * 0.92f / 100.0f), FLinearColor(0.61f,0.68f,0.66f), false);
        for (int32 TowerSide : { -1, 1 })
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerFrontPlinth_%02d_%d"), Index + 1, TowerSide),
                FVector(Tower.X,Tower.Y+TowerSide*(Depth*0.5f+10.0f),BaseZ+18.0f),FVector(Width*1.02f/100.0f,0.07f,0.36f),FLinearColor(0.35f,0.41f,0.40f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerFrontPlinthMoulding_%02d_%d"), Index + 1, TowerSide),
                FVector(Tower.X,Tower.Y+TowerSide*(Depth*0.5f+14.0f),BaseZ+37.0f),FVector(Width*1.04f/100.0f,0.03f,0.04f),FLinearColor(0.62f,0.67f,0.64f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSidePlinth_%02d_%d"), Index + 1, TowerSide),
                FVector(Tower.X+TowerSide*(Width*0.5f+10.0f),Tower.Y,BaseZ+18.0f),FVector(0.07f,Depth*1.02f/100.0f,0.36f),FLinearColor(0.35f,0.41f,0.40f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSidePlinthMoulding_%02d_%d"), Index + 1, TowerSide),
                FVector(Tower.X+TowerSide*(Width*0.5f+14.0f),Tower.Y,BaseZ+37.0f),FVector(0.03f,Depth*1.04f/100.0f,0.04f),FLinearColor(0.62f,0.67f,0.64f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideTopCornice_%02d_%d"), Index + 1, TowerSide),
                FVector(Tower.X+TowerSide*(Width*0.5f+12.0f),Tower.Y,BaseZ+Height+20.0f),FVector(0.08f,Depth*1.08f/100.0f,0.12f),FLinearColor(0.34f,0.40f,0.42f),false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideTopCorniceFillet_%02d_%d"), Index + 1, TowerSide),
                FVector(Tower.X+TowerSide*(Width*0.5f+17.0f),Tower.Y,BaseZ+Height+27.0f),FVector(0.03f,Depth*1.10f/100.0f,0.03f),FLinearColor(0.68f,0.74f,0.72f),false);
            for (int32 TowerEdge : { -1, 1 })
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideCornerPilaster_%02d_%d_%d"), Index + 1, TowerSide, TowerEdge),
                    FVector(Tower.X+TowerSide*(Width*0.5f+8.0f),Tower.Y+TowerEdge*(Depth*0.5f-14.0f),BaseZ+Height*0.5f),FVector(0.08f,0.18f,Height*0.92f/100.0f),FLinearColor(0.61f,0.68f,0.66f),false);
            const float SideFaceX = Tower.X + TowerSide * (Width * 0.5f + 10.0f);
            for (int32 Floor = 1; Floor < 7; ++Floor)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideFloorBand_%02d_%d_%d"), Index + 1, TowerSide, Floor),
                    FVector(SideFaceX,Tower.Y,BaseZ+Height*Floor/7.0f),FVector(0.05f,Depth*1.02f/100.0f,0.06f),FLinearColor(0.68f,0.75f,0.72f),false);
            }
            for (int32 Seam = -1; Seam <= 1; Seam += 2)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideVerticalSeam_%02d_%d_%d"), Index + 1, TowerSide, Seam),
                    FVector(Tower.X+TowerSide*(Width*0.5f+11.0f),Tower.Y+Seam*Depth*0.11f,BaseZ+Height*0.5f),FVector(0.06f,0.05f,Height*0.86f/100.0f),FLinearColor(0.47f,0.55f,0.53f),false);
            for (int32 Floor = 1; Floor < 7; ++Floor)
            {
                const float SideWindowZ = BaseZ + Height * (Floor - 0.5f) / 7.0f;
                for (int32 Bay = -1; Bay <= 1; ++Bay)
                {
                    const float SideWindowY = Tower.Y + Bay * Depth * 0.22f;
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideWindowFrame_%02d_%d_%d_%d"), Index + 1, TowerSide, Floor, Bay + 2),
                        FVector(SideFaceX-TowerSide*1.0f,SideWindowY,SideWindowZ),FVector(0.10f,Depth*0.13f/100.0f,Height*0.055f/100.0f),FLinearColor(0.20f,0.27f,0.29f),false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideWindowGlass_%02d_%d_%d_%d"), Index + 1, TowerSide, Floor, Bay + 2),
                        FVector(SideFaceX+TowerSide*5.0f,SideWindowY,SideWindowZ),FVector(0.04f,Depth*0.105f/100.0f,Height*0.040f/100.0f),FLinearColor(0.44f,0.62f,0.65f),false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideWindowSill_%02d_%d_%d_%d"), Index + 1, TowerSide, Floor, Bay + 2),
                        FVector(SideFaceX+TowerSide*7.0f,SideWindowY,SideWindowZ-Height*0.025f/100.0f),FVector(0.04f,Depth*0.15f/100.0f,0.04f),FLinearColor(0.65f,0.72f,0.68f),false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideWindowCenterMullion_%02d_%d_%d_%d"), Index + 1, TowerSide, Floor, Bay + 2),
                        FVector(SideFaceX+TowerSide*7.0f,SideWindowY,SideWindowZ),FVector(0.04f,0.03f,Height*0.043f/100.0f),FLinearColor(0.65f,0.73f,0.69f),false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideWindowTransom_%02d_%d_%d_%d"), Index + 1, TowerSide, Floor, Bay + 2),
                        FVector(SideFaceX+TowerSide*7.0f,SideWindowY,SideWindowZ),FVector(0.04f,Depth*0.11f/100.0f,0.03f),FLinearColor(0.65f,0.73f,0.69f),false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideWindowApron_%02d_%d_%d_%d"), Index + 1, TowerSide, Floor, Bay + 2),
                        FVector(SideFaceX+TowerSide*8.0f,SideWindowY,SideWindowZ-Height*0.04f/100.0f),FVector(0.04f,Depth*0.17f/100.0f,0.05f),FLinearColor(0.56f,0.62f,0.60f),false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideWindowLintel_%02d_%d_%d_%d"), Index + 1, TowerSide, Floor, Bay + 2),
                        FVector(SideFaceX+TowerSide*8.0f,SideWindowY,SideWindowZ+Height*0.035f/100.0f),FVector(0.04f,Depth*0.16f/100.0f,0.05f),FLinearColor(0.65f,0.72f,0.68f),false);
                    for (int32 JambSide : { -1, 1 })
                        AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerSideWindowJamb_%02d_%d_%d_%d_%d"), Index + 1, TowerSide, Floor, Bay + 2, JambSide),
                            FVector(SideFaceX+TowerSide*7.0f,SideWindowY+JambSide*Depth*0.065f,SideWindowZ),FVector(0.04f,0.03f,Height*0.052f/100.0f),FLinearColor(0.65f,0.72f,0.68f),false);
                }
            }
        }
        for (int32 Floor = 1; Floor < 7; ++Floor)
        {
            for (int32 Face : { -1, 1 })
            {
                for (int32 Column = -1; Column <= 1; ++Column)
                {
                    const float WindowX = Tower.X + Column * Width * 0.26f;
                    const float WindowZ = BaseZ + Height * Floor / 7.0f;
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerGlazingTransom_%02d_%02d_%d_%d"), Index + 1, Floor, Face, Column + 2),
                        FVector(WindowX, Tower.Y + Face * (Depth * 0.5f + 12.0f), WindowZ), FVector(Width * 0.225f / 100.0f, 0.04f, 0.05f), FLinearColor(0.83f,0.87f,0.84f), false);
                    for (int32 MullionSide : { -1, 1 })
                        AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerGlazingMullion_%02d_%02d_%d_%d_%d"), Index + 1, Floor, Face, Column + 2, MullionSide),
                            FVector(WindowX + MullionSide * Width * 0.105f, Tower.Y + Face * (Depth * 0.5f + 12.0f), BaseZ + Height * (Floor - 0.5f) / 7.0f),
                            FVector(0.04f,0.04f,Height * 0.72f / 7.0f / 100.0f), FLinearColor(0.68f,0.75f,0.72f), false);
                }
            }
        }
        for (int32 Column = -1; Column <= 1; ++Column)
        {
            for (int32 FaceIndex = 0; FaceIndex < 2; ++FaceIndex)
            {
                const int32 Face = FaceIndex == 0 ? -1 : 1;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerGlass_%02d_%02d_%02d"), Index + 1, Column + 1, Face),
                    FVector(Tower.X + Column * Width * 0.26f,
                        Tower.Y + Face * (Depth * 0.5f + 6.0f), BaseZ + Height * 0.53f),
                    FVector(0.30f, 0.10f, Height * 0.78f / 100.0f),
                    FLinearColor(0.44f, 0.62f, 0.65f), false);
            }
        }
        for (int32 Floor = 1; Floor < 7; ++Floor)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("TowerFloorBand_%02d_%02d"), Index + 1, Floor),
                FVector(Tower.X, Tower.Y, BaseZ + Height * Floor / 7.0f),
                FVector(Width * 1.04f / 100.0f, Depth * 1.04f / 100.0f, 0.12f),
                FLinearColor(0.55f, 0.66f, 0.65f), false);
        }
    }

    // Large mansions with wings, a raised upper floor, roof slabs and a columned entrance.
    struct FMansionSpec { float X; float Y; float Scale; FLinearColor Wall; };
    const FMansionSpec Mansions[] = {
        { 6800.0f,-2600.0f, 0.92f, FLinearColor(0.78f, 0.70f, 0.56f) },
        { 8500.0f,-2600.0f, 1.05f, FLinearColor(0.72f, 0.63f, 0.49f) },
        {10200.0f,-2600.0f, 0.90f, FLinearColor(0.82f, 0.76f, 0.64f) }
    };
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Mansions); ++Index)
    {
        const FMansionSpec& M = Mansions[Index];
        const float S = M.Scale * 3.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMain_%02d"), Index + 1),
            FVector(M.X, M.Y, 115.0f), FVector(4.3f * S, 3.0f * S, 1.8f * S), M.Wall);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingL_%02d"), Index + 1),
            FVector(M.X - 245.0f * S, M.Y, 92.0f), FVector(1.9f * S, 2.6f * S, 1.35f * S),
            FLinearColor(0.70f, 0.62f, 0.49f));
        AddFacadeDoor(FString::Printf(TEXT("MansionWingDoor_%02d"), Index + 1), M.X - 245.0f*S, M.Y - 130.0f*S, 52.0f*S, 42.0f*S, 104.0f*S, -1.0f, FLinearColor(0.35f,0.24f,0.18f));
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTower_%02d"), Index + 1),
            FVector(M.X + 245.0f * S, M.Y, 190.0f), FVector(1.9f * S, 2.6f * S, 3.3f * S),
            FLinearColor(0.83f, 0.77f, 0.65f));
        AddFacadeDoor(FString::Printf(TEXT("MansionTowerDoor_%02d"), Index + 1), M.X + 245.0f*S, M.Y - 130.0f*S, 52.0f*S, 42.0f*S, 104.0f*S, -1.0f, FLinearColor(0.35f,0.24f,0.18f));
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionUpperFloor_%02d"), Index + 1),
            FVector(M.X, M.Y, 250.0f * S), FVector(2.25f * S, 2.1f * S, 0.95f * S),
            FLinearColor(0.85f, 0.79f, 0.68f));
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionRoof_%02d"), Index + 1),
            FVector(M.X, M.Y, 302.0f * S), FVector(2.7f * S, 2.45f * S, 0.22f * S),
            FLinearColor(0.30f, 0.24f, 0.20f), false);
        AddFurnishedRoom(1000 + Index*10, 0, FVector(M.X, M.Y, 0.0f), 3.5f*S*100.0f, 2.3f*S*100.0f, 25.0f*S, false, false, 225.0f*S);
        AddFurnishedRoom(1000 + Index*10, 1, FVector(M.X, M.Y, 0.0f), 3.5f*S*100.0f, 2.3f*S*100.0f, 250.0f*S, false, false, 0.0f);
        AddFurnishedRoom(1001 + Index*10, 0, FVector(M.X-245.0f*S,M.Y,0.0f), 1.5f*S*100.0f, 2.0f*S*100.0f, 25.0f*S, false, false);
        for (int32 TowerFloor=0; TowerFloor<3; ++TowerFloor)
            AddFurnishedRoom(1002 + Index*10, TowerFloor, FVector(M.X+245.0f*S,M.Y,0.0f), 1.5f*S*100.0f, 2.0f*S*100.0f, (25.0f+TowerFloor*90.0f)*S, false, false, TowerFloor<2 ? 90.0f*S : 0.0f);
        for (int32 ChimneySide = -1; ChimneySide <= 1; ChimneySide += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneyFlashing_%02d_%d"), Index + 1, ChimneySide), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 70.0f * S, 312.0f * S), FVector(0.46f * S, 0.46f * S, 0.07f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneyBase_%02d_%d"), Index + 1, ChimneySide), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 70.0f * S, 319.0f * S), FVector(0.40f * S, 0.40f * S, 0.05f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimney_%02d_%d"), Index + 1, ChimneySide), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 70.0f * S, 329.0f * S), FVector(0.36f * S, 0.36f * S, 0.32f * S), FLinearColor(0.54f, 0.45f, 0.36f), false);
            for (int32 ChimneyRib = -1; ChimneyRib <= 1; ChimneyRib += 2)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneyRib_%02d_%d_%d"), Index + 1, ChimneySide, ChimneyRib), FVector(M.X + (ChimneySide * 150.0f + ChimneyRib * 13.0f) * S, M.Y + 50.0f * S, 329.0f * S), FVector(0.04f * S, 0.04f * S, 0.24f * S), FLinearColor(0.69f, 0.55f, 0.41f), false);
            for (int32 ChimneySeam = 0; ChimneySeam < 2; ++ChimneySeam)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneySeam_%02d_%d_%d"), Index + 1, ChimneySide, ChimneySeam + 1), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 49.0f * S, (325.0f + ChimneySeam * 8.0f) * S), FVector(0.24f * S, 0.04f * S, 0.03f * S), FLinearColor(0.75f, 0.61f, 0.44f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneyBand_%02d_%d"), Index + 1, ChimneySide), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 70.0f * S, 337.0f * S), FVector(0.40f * S, 0.40f * S, 0.04f * S), FLinearColor(0.69f, 0.55f, 0.41f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneyCollar_%02d_%d"), Index + 1, ChimneySide), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 70.0f * S, 343.0f * S), FVector(0.44f * S, 0.44f * S, 0.04f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneyCap_%02d_%d"), Index + 1, ChimneySide), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 70.0f * S, 349.0f * S), FVector(0.48f * S, 0.48f * S, 0.08f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneyOpening_%02d_%d"), Index + 1, ChimneySide), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 70.0f * S, 354.0f * S), FVector(0.20f * S, 0.20f * S, 0.02f * S), FLinearColor(0.18f, 0.14f, 0.12f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainChimneyOpeningLip_%02d_%d"), Index + 1, ChimneySide), FVector(M.X + ChimneySide * 150.0f * S, M.Y + 70.0f * S, 355.0f * S), FVector(0.23f * S, 0.04f * S, 0.02f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainRoofRidge_%02d"), Index + 1), FVector(M.X, M.Y, 326.0f * S), FVector(2.5f * S, 0.12f * S, 0.06f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        for (int32 RoofCourse = 0; RoofCourse < 5; ++RoofCourse)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainRoofCourse_%02d_%d"), Index + 1, RoofCourse + 1), FVector(M.X, M.Y + (-90.0f + RoofCourse * 45.0f) * S, 315.0f * S), FVector(2.48f * S, 0.025f * S, 0.018f * S), FLinearColor(0.39f,0.31f,0.25f), false);
        for (int32 RidgeEnd = -1; RidgeEnd <= 1; RidgeEnd += 2)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainRidgeCap_%02d_%d"), Index + 1, RidgeEnd), FVector(M.X + RidgeEnd * 255.0f * S, M.Y, 316.0f * S), FVector(0.09f * S, 0.16f * S, 0.09f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainEaveTrim_%02d"), Index + 1), FVector(M.X, M.Y - 126.0f * S, 294.0f * S), FVector(2.7f * S, 0.08f * S, 0.12f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        for (int32 MainBracket = -2; MainBracket <= 2; ++MainBracket)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionMainEaveBracket_%02d_%d"), Index + 1, MainBracket + 3), FVector(M.X + MainBracket * 115.0f * S, M.Y - 130.0f * S, 284.0f * S), FVector(0.07f * S, 0.09f * S, 0.42f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWindowFrame_DoorJamb_%02d"), Index + 1), FVector(M.X, M.Y - 155.0f * S, 52.0f * S), FVector(0.25f * S,0.08f,1.04f * S), FLinearColor(0.91f,0.86f,0.73f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWindowFrame_DoorLeaf_%02d"), Index + 1), FVector(M.X, M.Y - 159.0f * S, 52.0f * S), FVector(0.18f * S,0.04f,0.92f * S), FLinearColor(0.35f,0.24f,0.18f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWindowFrame_DoorGlass_%02d"), Index + 1), FVector(M.X, M.Y - 161.0f * S, 75.0f * S), FVector(0.11f * S,0.02f,0.30f * S), FLinearColor(0.43f,0.62f,0.64f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWindowFrame_DoorHandle_%02d"), Index + 1), FVector(M.X + 6.0f * S, M.Y - 162.0f * S, 45.0f * S), FVector(0.025f * S,0.02f,0.035f * S), FLinearColor(0.84f,0.69f,0.38f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionFrontCornice_%02d"), Index + 1),
            FVector(M.X, M.Y - 154.0f * S, 204.0f * S), FVector(3.48f * S, 0.08f * S, 0.10f * S),
            FLinearColor(0.72f, 0.59f, 0.36f), false);
        for (int32 WindowFloor = 0; WindowFloor < 2; ++WindowFloor)
        {
            const float WindowZ = WindowFloor == 0 ? 146.0f * S : 226.0f * S;
            const float WindowOffsets[] = { -132.0f, -44.0f, 44.0f, 132.0f };
            for (int32 WindowIndex = 0; WindowIndex < UE_ARRAY_COUNT(WindowOffsets); ++WindowIndex)
            {
                const float WindowX = M.X + WindowOffsets[WindowIndex] * S;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWindowFrame_%02d_%d_%d"), Index + 1, WindowFloor + 1, WindowIndex + 1),
                    FVector(WindowX, M.Y - 153.0f * S, WindowZ), FVector(0.48f * S, 0.08f * S, 0.52f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWindowGlass_%02d_%d_%d"), Index + 1, WindowFloor + 1, WindowIndex + 1),
                    FVector(WindowX, M.Y - 158.0f * S, WindowZ), FVector(0.36f * S, 0.04f * S, 0.40f * S), FLinearColor(0.39f, 0.57f, 0.59f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWindowMullion_%02d_%d_%d"), Index + 1, WindowFloor + 1, WindowIndex + 1),
                    FVector(WindowX, M.Y - 161.0f * S, WindowZ), FVector(0.04f * S, 0.03f * S, 0.40f * S), FLinearColor(0.93f, 0.89f, 0.81f), false);
            }
        }
        for (int32 SideWindowFloor = 0; SideWindowFloor < 2; ++SideWindowFloor)
        {
            const float SideWindowZ = SideWindowFloor == 0 ? 146.0f * S : 226.0f * S;
            for (int32 BuildingSide = -1; BuildingSide <= 1; BuildingSide += 2)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowFrame_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 218.0f * S, M.Y - 70.0f * S, SideWindowZ), FVector(0.08f * S, 0.48f * S, 0.52f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowInnerTrim_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 221.0f * S, M.Y - 70.0f * S, SideWindowZ), FVector(0.03f * S, 0.40f * S, 0.44f * S), FLinearColor(0.78f, 0.66f, 0.47f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowGlass_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 222.0f * S, M.Y - 70.0f * S, SideWindowZ), FVector(0.04f * S, 0.36f * S, 0.40f * S), FLinearColor(0.39f, 0.57f, 0.59f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowMullion_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 225.0f * S, M.Y - 70.0f * S, SideWindowZ), FVector(0.03f * S, 0.04f * S, 0.40f * S), FLinearColor(0.93f, 0.89f, 0.81f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowCenterMullion_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 228.0f * S, M.Y - 70.0f * S, SideWindowZ), FVector(0.03f * S, 0.04f * S, 0.36f * S), FLinearColor(0.93f, 0.89f, 0.81f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowTransom_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 228.0f * S, M.Y - 70.0f * S, SideWindowZ + 4.0f * S), FVector(0.03f * S, 0.32f * S, 0.04f * S), FLinearColor(0.93f, 0.89f, 0.81f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowLintel_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 222.0f * S, M.Y - 70.0f * S, SideWindowZ + 30.0f * S), FVector(0.12f * S, 0.60f * S, 0.08f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowKeystone_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 218.0f * S, M.Y - 70.0f * S, SideWindowZ + 36.0f * S), FVector(0.10f * S, 0.14f * S, 0.07f * S), FLinearColor(0.78f, 0.66f, 0.47f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowSill_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 222.0f * S, M.Y - 70.0f * S, SideWindowZ - 30.0f * S), FVector(0.12f * S, 0.60f * S, 0.08f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApron_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 218.0f * S, M.Y - 70.0f * S, SideWindowZ - 50.0f * S), FVector(0.04f * S, 0.32f * S, 0.20f * S), FLinearColor(0.67f, 0.56f, 0.43f), false);
                for (int32 ApronLine = -1; ApronLine <= 1; ApronLine += 2)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApronLine_%02d_%d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1, ApronLine), FVector(M.X + BuildingSide * 221.0f * S, M.Y - 70.0f * S, SideWindowZ + (-50.0f + ApronLine * 5.0f) * S), FVector(0.03f * S, 0.22f * S, 0.02f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                for (int32 ApronEdge = -1; ApronEdge <= 1; ApronEdge += 2)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApronEdge_%02d_%d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1, ApronEdge), FVector(M.X + BuildingSide * 221.0f * S, M.Y + (-70.0f + ApronEdge * 13.0f) * S, SideWindowZ - 50.0f * S), FVector(0.03f * S, 0.02f * S, 0.16f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApronBottom_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 221.0f * S, M.Y - 70.0f * S, SideWindowZ - 60.0f * S), FVector(0.03f * S, 0.26f * S, 0.02f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApronTop_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 221.0f * S, M.Y - 70.0f * S, SideWindowZ - 40.0f * S), FVector(0.03f * S, 0.26f * S, 0.02f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                for (int32 ApronTopCap = -1; ApronTopCap <= 1; ApronTopCap += 2)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApronTopCap_%02d_%d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1, ApronTopCap), FVector(M.X + BuildingSide * 221.0f * S, M.Y + (-70.0f + ApronTopCap * 12.0f) * S, SideWindowZ - 40.0f * S), FVector(0.04f * S, 0.02f * S, 0.03f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApronCenter_%02d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1), FVector(M.X + BuildingSide * 221.0f * S, M.Y - 70.0f * S, SideWindowZ - 50.0f * S), FVector(0.03f * S, 0.02f * S, 0.16f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
                for (int32 ApronFlute = -1; ApronFlute <= 1; ApronFlute += 2)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApronFlute_%02d_%d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1, ApronFlute), FVector(M.X + BuildingSide * 221.0f * S, M.Y + (-70.0f + ApronFlute * 5.0f) * S, SideWindowZ - 50.0f * S), FVector(0.03f * S, 0.01f * S, 0.10f * S), FLinearColor(0.62f, 0.50f, 0.33f), false);
                for (int32 ApronPin = -1; ApronPin <= 1; ApronPin += 2)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowApronPin_%02d_%d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1, ApronPin), FVector(M.X + BuildingSide * 221.0f * S, M.Y + (-70.0f + ApronPin * 8.0f) * S, SideWindowZ - 50.0f * S), FVector(0.04f * S, 0.03f * S, 0.03f * S), FLinearColor(0.50f, 0.40f, 0.26f), false);
                for (int32 SillBracket = -1; SillBracket <= 1; SillBracket += 2)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionSideWindowSillBracket_%02d_%d_%d_%d"), Index + 1, BuildingSide, SideWindowFloor + 1, SillBracket), FVector(M.X + BuildingSide * 226.0f * S, M.Y + (-70.0f + SillBracket * 18.0f) * S, SideWindowZ - 38.0f * S), FVector(0.05f * S, 0.05f * S, 0.10f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
            }
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingRoof_%02d"), Index + 1),
            FVector(M.X - 245.0f * S, M.Y, 166.0f * S), FVector(2.15f * S, 2.82f * S, 0.24f * S),
            FLinearColor(0.34f, 0.27f, 0.21f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingRoofRidge_%02d"), Index + 1), FVector(M.X - 245.0f * S, M.Y, 180.0f * S), FVector(1.95f * S, 0.12f * S, 0.05f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        for (int32 RidgeEnd = -1; RidgeEnd <= 1; RidgeEnd += 2)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingRidgeCap_%02d_%d"), Index + 1, RidgeEnd), FVector(M.X - 245.0f * S + RidgeEnd * 195.0f * S, M.Y, 180.0f * S), FVector(0.08f * S, 0.16f * S, 0.08f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerRoof_%02d"), Index + 1),
            FVector(M.X + 245.0f * S, M.Y, 365.0f * S), FVector(2.15f * S, 2.8f * S, 0.24f * S),
            FLinearColor(0.34f, 0.27f, 0.21f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerRoofRidge_%02d"), Index + 1), FVector(M.X + 245.0f * S, M.Y, 379.0f * S), FVector(1.95f * S, 0.12f * S, 0.05f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        for (int32 RidgeEnd = -1; RidgeEnd <= 1; RidgeEnd += 2)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerRidgeCap_%02d_%d"), Index + 1, RidgeEnd), FVector(M.X + 245.0f * S + RidgeEnd * 195.0f * S, M.Y, 379.0f * S), FVector(0.08f * S, 0.16f * S, 0.08f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingEaveTrim_%02d"), Index + 1), FVector(M.X - 245.0f * S, M.Y - 143.0f * S, 158.0f * S), FVector(2.15f * S, 0.08f * S, 0.10f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerEaveTrim_%02d"), Index + 1), FVector(M.X + 245.0f * S, M.Y - 142.0f * S, 357.0f * S), FVector(2.15f * S, 0.08f * S, 0.10f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        for (int32 WingBracket = 0; WingBracket < 2; ++WingBracket)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingEaveBracket_%02d_%d"), Index + 1, WingBracket + 1), FVector(M.X - 245.0f * S, M.Y - 147.0f * S, (112.0f + WingBracket * 33.0f) * S), FVector(0.07f * S, 0.09f * S, 0.22f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        for (int32 TowerBracket = 0; TowerBracket < 2; ++TowerBracket)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerEaveBracket_%02d_%d"), Index + 1, TowerBracket + 1), FVector(M.X + 245.0f * S, M.Y - 146.0f * S, (320.0f + TowerBracket * 25.0f) * S), FVector(0.07f * S, 0.09f * S, 0.22f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        for (int32 WingWindow = 0; WingWindow < 2; ++WingWindow)
        {
            const float WindowX = M.X + (WingWindow == 0 ? -300.0f : -190.0f) * S;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingWindowFrame_%02d_%d"), Index + 1, WingWindow + 1), FVector(WindowX, M.Y - 134.0f * S, 92.0f * S), FVector(0.48f * S, 0.08f * S, 0.58f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingWindowGlass_%02d_%d"), Index + 1, WingWindow + 1), FVector(WindowX, M.Y - 139.0f * S, 92.0f * S), FVector(0.44f * S, 0.04f * S, 0.42f * S), FLinearColor(0.39f, 0.57f, 0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingWindowMullion_%02d_%d"), Index + 1, WingWindow + 1), FVector(WindowX, M.Y - 142.0f * S, 92.0f * S), FVector(0.04f * S, 0.03f * S, 0.42f * S), FLinearColor(0.93f, 0.89f, 0.81f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionWingWindowSill_%02d_%d"), Index + 1, WingWindow + 1), FVector(WindowX, M.Y - 144.0f * S, 63.0f * S), FVector(0.56f * S, 0.12f * S, 0.08f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        }
        for (int32 TowerFloor = 0; TowerFloor < 3; ++TowerFloor)
        {
            const float WindowZ = (95.0f + TowerFloor * 90.0f) * S;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerWindowFrame_%02d_%d"), Index + 1, TowerFloor + 1), FVector(M.X + 245.0f * S, M.Y - 134.0f * S, WindowZ), FVector(0.54f * S, 0.08f * S, 0.60f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerWindowGlass_%02d_%d"), Index + 1, TowerFloor + 1), FVector(M.X + 245.0f * S, M.Y - 139.0f * S, WindowZ), FVector(0.48f * S, 0.04f * S, 0.46f * S), FLinearColor(0.39f, 0.57f, 0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerWindowMullion_%02d_%d"), Index + 1, TowerFloor + 1), FVector(M.X + 245.0f * S, M.Y - 142.0f * S, WindowZ), FVector(0.04f * S, 0.03f, 0.46f * S), FLinearColor(0.93f, 0.89f, 0.81f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerWindowSill_%02d_%d"), Index + 1, TowerFloor + 1), FVector(M.X + 245.0f * S, M.Y - 144.0f * S, WindowZ - 29.0f * S), FVector(0.62f * S, 0.12f * S, 0.08f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        }
        for (int32 TowerEdge = -1; TowerEdge <= 1; TowerEdge += 2)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionTowerPilaster_%02d_%d"), Index + 1, TowerEdge), FVector(M.X + (245.0f + TowerEdge * 92.0f) * S, M.Y - 130.0f * S, 224.0f * S), FVector(0.12f * S, 0.12f * S, 2.60f * S), FLinearColor(0.72f, 0.59f, 0.36f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionPortico_%02d"), Index + 1),
            FVector(M.X, M.Y - 190.0f * S, 45.0f), FVector(1.7f * S, 0.9f * S, 0.18f * S),
            FLinearColor(0.72f, 0.59f, 0.36f));
        for (int32 Pillar = -1; Pillar <= 1; ++Pillar)
        {
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("MansionPillar_%02d_%02d"), Index + 1, Pillar + 2),
                FVector(M.X + Pillar * 66.0f * S, M.Y - 190.0f * S, 88.0f * S),
                FVector(0.14f * S, 0.14f * S, 0.82f * S), FLinearColor(0.91f, 0.86f, 0.73f));
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionGarden_%02d"), Index + 1),
            FVector(M.X, M.Y + 900.0f * S, 12.0f), FVector(5.0f * S, 4.2f * S, 0.18f * S),
            Green, false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MansionDriveway_%02d"), Index + 1),
            FVector(M.X, M.Y - 360.0f * S, 18.0f), FVector(1.8f * S, 3.2f * S, 0.24f * S),
            Concrete, false);
        // Decorative front gate and lanterns leave the central driveway lane open; no new collisions.
        for(int32 GateSide=-1;GateSide<=1;GateSide+=2){
            const float GateX=M.X+GateSide*240.0f*S,GateY=M.Y-500.0f*S;
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionGatePier_%02d_%d"),Index+1,GateSide),FVector(GateX,GateY,78.0f*S),FVector(0.34f*S,0.34f*S,1.56f*S),FLinearColor(0.63f,0.54f,0.39f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionGatePierCap_%02d_%d"),Index+1,GateSide),FVector(GateX,GateY,160.0f*S),FVector(0.48f*S,0.48f*S,0.12f*S),FLinearColor(0.77f,0.65f,0.40f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionGatePierFinial_%02d_%d"),Index+1,GateSide),FVector(GateX,GateY,170.0f*S),FVector(0.18f*S,0.18f*S,0.08f*S),FLinearColor(0.84f,0.77f,0.61f),false);
            const float LeafX=M.X+GateSide*178.0f*S;
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionGateLeaf_%02d_%d"),Index+1,GateSide),FVector(LeafX,GateY,62.0f*S),FVector(1.24f*S,0.10f*S,0.10f*S),FLinearColor(0.31f,0.33f,0.29f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionGateTopRail_%02d_%d"),Index+1,GateSide),FVector(LeafX,GateY,106.0f*S),FVector(1.18f*S,0.08f*S,0.08f*S),FLinearColor(0.47f,0.45f,0.36f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionGateBottomRail_%02d_%d"),Index+1,GateSide),FVector(LeafX,GateY,34.0f*S),FVector(1.18f*S,0.08f*S,0.08f*S),FLinearColor(0.47f,0.45f,0.36f),false);
            for(int32 Picket=0;Picket<5;++Picket)AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionGatePicket_%02d_%d_%d"),Index+1,GateSide,Picket+1),FVector(M.X+GateSide*(132.0f+Picket*23.0f)*S,GateY,69.0f*S),FVector(0.05f*S,0.08f*S,0.68f*S),FLinearColor(0.68f,0.64f,0.52f),false);
            AddPrimitive(CylinderMesh,*FString::Printf(TEXT("MansionGateLanternPost_%02d_%d"),Index+1,GateSide),FVector(GateX,GateY,218.0f*S),FVector(0.10f*S,0.10f*S,0.46f*S),FLinearColor(0.29f,0.19f,0.10f),false);
            AddPrimitive(SphereMesh,*FString::Printf(TEXT("MansionGateLantern_%02d_%d"),Index+1,GateSide),FVector(GateX,GateY,244.0f*S),FVector(0.20f*S,0.20f*S,0.20f*S),FLinearColor(0.84f,0.72f,0.48f),false);
        }
        // Stone pavers make a visual walkway between the driveway and front portico.
        for(int32 WalkStep=0;WalkStep<6;++WalkStep)AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionWalkPaver_%02d_%d"),Index+1,WalkStep+1),FVector(M.X,M.Y+(-205.0f-WalkStep*43.0f)*S,22.0f*S),FVector(0.74f*S,0.32f*S,0.07f*S),FLinearColor(0.70f,0.66f,0.56f),false);
        for(int32 GardenSide=-1;GardenSide<=1;GardenSide+=2){
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("MansionFrontPlanter_%02d_%d"),Index+1,GardenSide),FVector(M.X+GardenSide*330.0f*S,M.Y-310.0f*S,24.0f*S),FVector(1.28f*S,2.60f*S,0.14f*S),FLinearColor(0.36f,0.45f,0.32f),false);
            for(int32 Plant=0;Plant<4;++Plant){const FLinearColor PlantColor=Plant==2?FLinearColor(0.68f,0.45f,0.22f):FLinearColor(0.27f+0.025f*Plant,0.46f+0.03f*Plant,0.29f);AddPrimitive(SphereMesh,*FString::Printf(TEXT("MansionFrontShrub_%02d_%d_%d"),Index+1,GardenSide,Plant+1),FVector(M.X+GardenSide*(300.0f+Plant*20.0f)*S,M.Y+(-395.0f+Plant*54.0f)*S,50.0f*S),FVector(0.46f*S,0.44f*S,0.54f*S),PlantColor,false);}
        }
    }

    // Additional mid-rise buildings create a larger skyline along the residential edge.
    struct FMidRiseSpec { float X; float Y; float Height; float Width; float Depth; FLinearColor Color; };
    const FMidRiseSpec MidRise[] = {
        { -5150.0f,   700.0f, 540.0f, 420.0f, 280.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        { -3750.0f,   700.0f, 620.0f, 420.0f, 290.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        { -2300.0f,   700.0f, 700.0f, 420.0f, 300.0f, FLinearColor(0.486f, 0.459f, 0.420f) },
        { -1800.0f,   700.0f, 580.0f, 420.0f, 280.0f, FLinearColor(0.380f, 0.459f, 0.435f) },
        { -1300.0f,   700.0f, 650.0f, 420.0f, 290.0f, FLinearColor(0.424f, 0.459f, 0.518f) },
        {  -350.0f,   700.0f, 760.0f, 420.0f, 300.0f, FLinearColor(0.482f, 0.467f, 0.435f) },
        {  1450.0f,   700.0f, 600.0f, 420.0f, 280.0f, FLinearColor(0.361f, 0.439f, 0.482f) },
        {  1950.0f,   700.0f, 680.0f, 420.0f, 290.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        {  2350.0f,   700.0f, 560.0f, 420.0f, 300.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        {  3250.0f,   700.0f, 720.0f, 420.0f, 280.0f, FLinearColor(0.486f, 0.459f, 0.420f) },
        {  4650.0f,   700.0f, 630.0f, 420.0f, 290.0f, FLinearColor(0.380f, 0.459f, 0.435f) },
        { -5150.0f,  -700.0f, 620.0f, 400.0f, 280.0f, FLinearColor(0.396f, 0.475f, 0.522f) },
        { -3750.0f,  -700.0f, 560.0f, 400.0f, 290.0f, FLinearColor(0.463f, 0.435f, 0.404f) },
        { -3250.0f,  -700.0f, 700.0f, 400.0f, 300.0f, FLinearColor(0.365f, 0.451f, 0.502f) },
        { -2300.0f,  -700.0f, 590.0f, 400.0f, 280.0f, FLinearColor(0.482f, 0.467f, 0.427f) },
        { -1300.0f,  -700.0f, 650.0f, 400.0f, 290.0f, FLinearColor(0.396f, 0.467f, 0.427f) },
        {  -350.0f,  -700.0f, 720.0f, 400.0f, 300.0f, FLinearColor(0.412f, 0.447f, 0.486f) },
        {  1450.0f,  -700.0f, 580.0f, 400.0f, 280.0f, FLinearColor(0.431f, 0.482f, 0.439f) },
        {  3250.0f,  -700.0f, 680.0f, 400.0f, 290.0f, FLinearColor(0.455f, 0.435f, 0.408f) },
        {  4650.0f,  -700.0f, 610.0f, 400.0f, 300.0f, FLinearColor(0.373f, 0.455f, 0.502f) },
        { -5060.0f, -2350.0f, 560.0f, 280.0f, 260.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        { -4720.0f, -2350.0f, 650.0f, 280.0f, 270.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        { -3680.0f, -2350.0f, 720.0f, 290.0f, 260.0f, FLinearColor(0.486f, 0.459f, 0.420f) },
        { -3340.0f, -2350.0f, 610.0f, 290.0f, 270.0f, FLinearColor(0.380f, 0.459f, 0.435f) },
        { -2280.0f, -2350.0f, 540.0f, 280.0f, 260.0f, FLinearColor(0.424f, 0.459f, 0.518f) },
        { -1960.0f, -2350.0f, 680.0f, 280.0f, 270.0f, FLinearColor(0.482f, 0.467f, 0.435f) },
        { -1640.0f, -2350.0f, 590.0f, 280.0f, 260.0f, FLinearColor(0.361f, 0.439f, 0.482f) },
        { -1320.0f, -2350.0f, 620.0f, 280.0f, 270.0f, FLinearColor(0.408f, 0.471f, 0.506f) },
        {  -360.0f, -2350.0f, 520.0f, 270.0f, 250.0f, FLinearColor(0.467f, 0.455f, 0.427f) },
        {   -40.0f, -2350.0f, 700.0f, 270.0f, 250.0f, FLinearColor(0.345f, 0.431f, 0.478f) },
        {   280.0f, -2350.0f, 570.0f, 270.0f, 250.0f, FLinearColor(0.420f, 0.459f, 0.431f) },
        {   600.0f, -2350.0f, 640.0f, 270.0f, 250.0f, FLinearColor(0.396f, 0.447f, 0.482f) },
        {  1400.0f, -2350.0f, 550.0f, 280.0f, 260.0f, FLinearColor(0.510f, 0.467f, 0.392f) },
        {  1740.0f, -2350.0f, 660.0f, 280.0f, 260.0f, FLinearColor(0.365f, 0.439f, 0.478f) },
        {  2080.0f, -2350.0f, 560.0f, 280.0f, 260.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        {  2420.0f, -2350.0f, 650.0f, 280.0f, 270.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        {  3320.0f, -2350.0f, 720.0f, 290.0f, 260.0f, FLinearColor(0.486f, 0.459f, 0.420f) },
        {  3680.0f, -2350.0f, 610.0f, 290.0f, 270.0f, FLinearColor(0.380f, 0.459f, 0.435f) },
        {  4720.0f, -2350.0f, 540.0f, 280.0f, 260.0f, FLinearColor(0.424f, 0.459f, 0.518f) },
        {  5080.0f, -2350.0f, 680.0f, 280.0f, 270.0f, FLinearColor(0.482f, 0.467f, 0.435f) },
        { -5060.0f, -4200.0f, 610.0f, 280.0f, 260.0f, FLinearColor(0.380f, 0.459f, 0.435f) },
        { -4720.0f, -4200.0f, 540.0f, 280.0f, 270.0f, FLinearColor(0.424f, 0.459f, 0.518f) },
        { -3680.0f, -4200.0f, 680.0f, 290.0f, 260.0f, FLinearColor(0.482f, 0.467f, 0.435f) },
        { -3340.0f, -4200.0f, 590.0f, 290.0f, 270.0f, FLinearColor(0.361f, 0.439f, 0.482f) },
        { -2280.0f, -4200.0f, 620.0f, 280.0f, 260.0f, FLinearColor(0.408f, 0.471f, 0.506f) },
        { -1960.0f, -4200.0f, 520.0f, 280.0f, 270.0f, FLinearColor(0.467f, 0.455f, 0.427f) },
        { -1640.0f, -4200.0f, 700.0f, 280.0f, 260.0f, FLinearColor(0.345f, 0.431f, 0.478f) },
        { -1320.0f, -4200.0f, 570.0f, 280.0f, 270.0f, FLinearColor(0.420f, 0.459f, 0.431f) },
        {  -360.0f, -4200.0f, 640.0f, 270.0f, 250.0f, FLinearColor(0.396f, 0.447f, 0.482f) },
        {   -40.0f, -4200.0f, 550.0f, 270.0f, 250.0f, FLinearColor(0.510f, 0.467f, 0.392f) },
        {   280.0f, -4200.0f, 660.0f, 270.0f, 250.0f, FLinearColor(0.365f, 0.439f, 0.478f) },
        {   600.0f, -4200.0f, 560.0f, 270.0f, 250.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        {  1400.0f, -4200.0f, 650.0f, 280.0f, 260.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        {  1740.0f, -4200.0f, 720.0f, 280.0f, 260.0f, FLinearColor(0.486f, 0.459f, 0.420f) },
        {  2080.0f, -4200.0f, 610.0f, 280.0f, 260.0f, FLinearColor(0.380f, 0.459f, 0.435f) },
        {  2420.0f, -4200.0f, 540.0f, 280.0f, 270.0f, FLinearColor(0.424f, 0.459f, 0.518f) },
        {  3320.0f, -4200.0f, 680.0f, 290.0f, 260.0f, FLinearColor(0.482f, 0.467f, 0.435f) },
        {  3680.0f, -4200.0f, 590.0f, 290.0f, 270.0f, FLinearColor(0.361f, 0.439f, 0.482f) },
        {  4720.0f, -4200.0f, 620.0f, 280.0f, 260.0f, FLinearColor(0.408f, 0.471f, 0.506f) },
        {  5080.0f, -4200.0f, 520.0f, 280.0f, 270.0f, FLinearColor(0.467f, 0.455f, 0.427f) },
        { -4900.0f, -5100.0f, 560.0f, 420.0f, 280.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        { -3500.0f, -5100.0f, 650.0f, 420.0f, 280.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        { -1800.0f, -5100.0f, 720.0f, 420.0f, 280.0f, FLinearColor(0.486f, 0.459f, 0.420f) },
        {   100.0f, -5100.0f, 610.0f, 420.0f, 280.0f, FLinearColor(0.380f, 0.459f, 0.435f) },
        {  1900.0f, -5100.0f, 540.0f, 420.0f, 280.0f, FLinearColor(0.424f, 0.459f, 0.518f) },
        {  3500.0f, -5100.0f, 680.0f, 420.0f, 280.0f, FLinearColor(0.482f, 0.467f, 0.435f) },
        {  4900.0f, -5100.0f, 590.0f, 420.0f, 280.0f, FLinearColor(0.361f, 0.439f, 0.482f) },
        { -7700.0f,   700.0f, 620.0f, 420.0f, 280.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        { -6300.0f,   700.0f, 700.0f, 420.0f, 280.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        { -7700.0f,  -700.0f, 600.0f, 420.0f, 280.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        { -6300.0f,  -700.0f, 680.0f, 420.0f, 280.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        { -7700.0f, -2350.0f, 560.0f, 420.0f, 280.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        { -6300.0f, -2350.0f, 650.0f, 420.0f, 280.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        { -7700.0f, -4200.0f, 610.0f, 420.0f, 280.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        { -6300.0f, -4200.0f, 680.0f, 420.0f, 280.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        { -7700.0f, -5100.0f, 560.0f, 420.0f, 280.0f, FLinearColor(0.416f, 0.467f, 0.502f) },
        { -6300.0f, -5100.0f, 650.0f, 420.0f, 280.0f, FLinearColor(0.408f, 0.435f, 0.475f) },
        {  6250.0f, -4750.0f, 590.0f, 420.0f, 280.0f, FLinearColor(0.54f,0.63f,0.64f) },
        {  7700.0f, -4750.0f, 650.0f, 420.0f, 280.0f, FLinearColor(0.68f,0.59f,0.49f) }
    };
    // Architectural finish pass for every mid-rise: a stronger base, floor cornices, facade rhythm, warm entry lights and capped parapets. Surface detail only; building envelopes and street alignment remain unchanged.
    const FLinearColor MidRiseTrim[] = { FLinearColor(0.82f,0.76f,0.65f),FLinearColor(0.73f,0.78f,0.74f),FLinearColor(0.78f,0.72f,0.64f),FLinearColor(0.67f,0.75f,0.77f),FLinearColor(0.81f,0.76f,0.67f),FLinearColor(0.72f,0.77f,0.69f),FLinearColor(0.76f,0.72f,0.67f),FLinearColor(0.75f,0.79f,0.76f) };
    const FLinearColor MidRiseAccent[] = { FLinearColor(0.78f,0.56f,0.26f),FLinearColor(0.72f,0.31f,0.27f),FLinearColor(0.29f,0.51f,0.57f),FLinearColor(0.38f,0.52f,0.32f),FLinearColor(0.65f,0.40f,0.28f),FLinearColor(0.34f,0.45f,0.60f),FLinearColor(0.70f,0.61f,0.32f),FLinearColor(0.32f,0.49f,0.44f) };
    for(int32 Index=0;Index<UE_ARRAY_COUNT(MidRise);++Index)
    {
        const FMidRiseSpec& B=MidRise[Index]; const float H=B.Height*3.8f,W=B.Width,D=B.Depth,Out=B.Y>=0.0f?-1.0f:1.0f,Front=B.Y+Out*(D*0.5f+3.0f);
        const FLinearColor Trim=MidRiseTrim[Index%UE_ARRAY_COUNT(MidRiseTrim)],Accent=MidRiseAccent[Index%UE_ARRAY_COUNT(MidRiseAccent)];
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("StreetFinishBaseCourse_%02d"),Index+1),FVector(B.X,Front,48.0f),FVector(W*0.98f/100.0f,0.05f,0.38f),FLinearColor(0.39f,0.36f,0.31f),false);
        for(int32 Floor=1;Floor<=4;++Floor)
        {
            const float Z=25.0f+H*Floor/5.0f;
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseCornice_%02d_%02d"),Index+1,Floor),FVector(B.X,Front+Out*2.0f,Z),FVector(W*1.015f/100.0f,0.04f,0.09f),Trim,false);
            for(int32 Bay=-2;Bay<=2;++Bay){const float WX=B.X+Bay*W*0.18f;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseSpandrel_%02d_%02d_%d"),Index+1,Floor,Bay+3),FVector(WX,Front+Out*2.0f,Z+H*0.054f),FVector(W*0.128f/100.0f,0.03f,H*0.014f/100.0f),Index%2?FLinearColor(0.70f,0.77f,0.75f):FLinearColor(0.76f,0.81f,0.77f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseMullion_%02d_%02d_%d"),Index+1,Floor,Bay+3),FVector(WX,Front+Out*3.0f,Z+H*0.072f),FVector(W*0.012f/100.0f,0.02f,H*0.12f/100.0f),Trim,false);}
        }
        for(int32 Edge : {-1,1})
        {
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseCornerTrim_%02d_%d"),Index+1,Edge),FVector(B.X+Edge*(W*0.5f-12.0f),Front+Out*3.0f,25.0f+H*0.5f),FVector(0.12f,0.04f,H*0.88f/100.0f),Trim,false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseAccentStrip_%02d_%d"),Index+1,Edge),FVector(B.X+Edge*(W*0.5f-34.0f),Front+Out*2.0f,25.0f+H*0.48f),FVector(W*0.045f/100.0f,0.03f,H*0.82f/100.0f),Index%2?FLinearColor(0.51f,0.59f,0.60f):FLinearColor(0.54f,0.54f,0.49f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseWallSconce_%02d_%d"),Index+1,Edge),FVector(B.X+Edge*W*0.39f,Front+Out*6.0f,116.0f),FVector(0.10f,0.05f,0.22f),FLinearColor(0.20f,0.25f,0.26f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseSconceGlass_%02d_%d"),Index+1,Edge),FVector(B.X+Edge*W*0.39f,Front+Out*8.0f,116.0f),FVector(0.06f,0.02f,0.14f),FLinearColor(0.94f,0.82f,0.57f),false);
        }
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseSignBand_%02d"),Index+1),FVector(B.X,Front+Out*5.0f,215.0f),FVector(W*0.68f/100.0f,0.08f,0.30f),Accent,false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseCanopyFinish_%02d"),Index+1),FVector(B.X,Front+Out*14.0f,185.0f),FVector(W*0.76f/100.0f,0.26f,0.08f),FLinearColor(0.29f,0.33f,0.33f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ArchFinishMidRiseRoofCopingFinish_%02d"),Index+1),FVector(B.X,B.Y,25.0f+H+43.0f),FVector(W*1.045f/100.0f,D*1.045f/100.0f,0.09f),FLinearColor(0.33f,0.36f,0.36f),false);
    }
    // Small human-scale planted corners repeat in the neighborhood and add shade, seating and pedestrian light.
    const FVector StreetscapeNodes[] = { FVector(-8400,-9900,0),FVector(-4200,-7025,0),FVector(-800,-5100,0),FVector(2800,-3200,0),FVector(5600,-180,0),FVector(-7000,2800,0),FVector(-2800,2800,0),FVector(1000,2800,0),FVector(4200,2800,0),FVector(-5600,-11800,0),FVector(4200,-11800,0),FVector(9800,2500,0) };
    for(int32 Node=0;Node<UE_ARRAY_COUNT(StreetscapeNodes);++Node)
    {
        const FVector P=StreetscapeNodes[Node]; const int32 Side=Node%2?1:-1;
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("StreetscapePlanter_%02d"),Node+1),FVector(P.X,P.Y,13.0f),FVector(1.32f,1.00f,0.12f),FLinearColor(0.43f,0.40f,0.33f),false);
        AddPrimitive(CylinderMesh,*FString::Printf(TEXT("StreetscapeTreeTrunk_%02d"),Node+1),FVector(P.X-23.0f,P.Y,88.0f),FVector(0.14f,0.14f,1.36f),Trunk,false);
        AddPrimitive(SphereMesh,*FString::Printf(TEXT("StreetscapeTreeCrown_%02d"),Node+1),FVector(P.X-23.0f,P.Y,181.0f),FVector(0.90f,0.88f,1.02f),Green,false);
        AddPrimitive(SphereMesh,*FString::Printf(TEXT("StreetscapeTreeLeafL_%02d"),Node+1),FVector(P.X-48.0f,P.Y-12.0f,188.0f),FVector(0.58f,0.55f,0.62f),FLinearColor(0.29f,0.51f,0.31f),false);
        AddPrimitive(SphereMesh,*FString::Printf(TEXT("StreetscapeTreeLeafR_%02d"),Node+1),FVector(P.X+3.0f,P.Y+14.0f,194.0f),FVector(0.55f,0.52f,0.60f),FLinearColor(0.30f,0.53f,0.32f),false);
        const float BX=P.X+Side*170.0f,BY=P.Y+18.0f;
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("StreetscapeBenchSeat_%02d"),Node+1),FVector(BX,BY,42.0f),FVector(1.12f,0.32f,0.08f),FLinearColor(0.46f,0.35f,0.24f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("StreetscapeBenchBack_%02d"),Node+1),FVector(BX,BY+Side*15.0f,73.0f),FVector(1.12f,0.07f,0.44f),FLinearColor(0.44f,0.33f,0.23f),false);
        AddPrimitive(CylinderMesh,*FString::Printf(TEXT("StreetscapePedLamp_%02d"),Node+1),FVector(P.X+142.0f,P.Y-Side*25.0f,112.0f),FVector(0.11f,0.11f,1.94f),FLinearColor(0.22f,0.25f,0.26f),false);
        AddPrimitive(SphereMesh,*FString::Printf(TEXT("StreetscapePedLampHead_%02d"),Node+1),FVector(P.X+142.0f,P.Y-Side*25.0f,210.0f),FVector(0.42f,0.28f,0.14f),FLinearColor(0.87f,0.79f,0.57f),false);
    }

    // Rooftop service details on all mid-rise buildings: solar modules, HVAC and a capped exhaust vent.
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(MidRise); ++Index)
    {
        const FMidRiseSpec& Building = MidRise[Index];
        const float Height = Building.Height * 3.8f;
        const float Width = Building.Width, Depth = Building.Depth;
        const float RoofZ = 25.0f + Height + 42.0f;
        const float SolarOffsets[] = { -0.22f, 0.0f, 0.22f };
        for (int32 Panel = 0; Panel < UE_ARRAY_COUNT(SolarOffsets); ++Panel)
        {
            const float PanelX = Building.X + SolarOffsets[Panel] * Width;
            const float PanelY = Building.Y - Depth * 0.22f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseSolarPanel_%02d_%02d"), Index + 1, Panel + 1),
                FVector(PanelX, PanelY, RoofZ + 7.0f), FVector(Width * 0.18f / 100.0f, Depth * 0.30f / 100.0f, 0.05f), FLinearColor(0.15f, 0.25f, 0.31f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseSolarCells_%02d_%02d"), Index + 1, Panel + 1),
                FVector(PanelX, PanelY, RoofZ + 10.0f), FVector(Width * 0.15f / 100.0f, Depth * 0.23f / 100.0f, 0.02f), FLinearColor(0.39f, 0.54f, 0.60f), false);
            for (int32 RailSide : { -1, 1 })
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseSolarMountRail_%02d_%02d_%d"), Index + 1, Panel + 1, RailSide),
                    FVector(PanelX, PanelY + RailSide * Depth * 0.13f, RoofZ + 4.0f), FVector(Width * 0.19f / 100.0f, 0.02f, 0.03f), FLinearColor(0.55f, 0.59f, 0.56f), false);
        }
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float UnitX = Building.X + Side * Width * 0.28f;
            const float UnitY = Building.Y + Depth * 0.32f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseHVAC_%02d_%d"), Index + 1, Side),
                FVector(UnitX, UnitY, RoofZ + 31.0f), FVector(0.70f, 0.62f, 0.54f), FLinearColor(0.34f, 0.38f, 0.40f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseHVACCover_%02d_%d"), Index + 1, Side),
                FVector(UnitX, UnitY, RoofZ + 59.0f), FVector(0.56f, 0.48f, 0.04f), FLinearColor(0.53f, 0.57f, 0.58f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseHVACGrille_%02d_%d"), Index + 1, Side),
                FVector(UnitX, UnitY - Depth * 0.045f, RoofZ + 28.0f), FVector(0.58f, 0.03f, 0.42f), FLinearColor(0.19f, 0.23f, 0.24f), false);
            for (int32 Fin = -2; Fin <= 2; ++Fin)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseHVACGrilleFin_%02d_%d_%d"), Index + 1, Side, Fin + 3),
                    FVector(UnitX + Fin * 9.0f, UnitY - Depth * 0.049f, RoofZ + 28.0f), FVector(0.03f, 0.02f, 0.36f), FLinearColor(0.65f, 0.68f, 0.65f), false);
            for (int32 Foot : { -1, 1 })
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseHVACFoot_%02d_%d_%d"), Index + 1, Side, Foot),
                    FVector(UnitX + Foot * 24.0f, UnitY, RoofZ + 2.0f), FVector(0.06f, 0.08f, 0.04f), FLinearColor(0.39f, 0.42f, 0.40f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseRoofVent_%02d"), Index + 1),
            FVector(Building.X, Building.Y + Depth * 0.06f, RoofZ + 25.0f), FVector(0.28f, 0.28f, 0.42f), FLinearColor(0.44f, 0.47f, 0.48f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseRoofVentCap_%02d"), Index + 1),
            FVector(Building.X, Building.Y + Depth * 0.06f, RoofZ + 47.0f), FVector(0.42f, 0.42f, 0.05f), FLinearColor(0.31f, 0.35f, 0.36f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseRoofVentGrille_%02d"), Index + 1),
            FVector(Building.X, Building.Y + Depth * 0.06f - 15.0f, RoofZ + 25.0f), FVector(0.03f, 0.30f, 0.30f), FLinearColor(0.27f, 0.30f, 0.31f), false);
        for (int32 Fin = -1; Fin <= 1; ++Fin)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseRoofVentFin_%02d_%d"), Index + 1, Fin + 2),
                FVector(Building.X + Fin * 7.0f, Building.Y + Depth * 0.06f - 15.0f, RoofZ + 25.0f), FVector(0.02f, 0.02f, 0.26f), FLinearColor(0.64f, 0.67f, 0.65f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseRoofVentCapEdge_%02d"), Index + 1),
            FVector(Building.X, Building.Y + Depth * 0.06f, RoofZ + 50.0f), FVector(0.46f, 0.46f, 0.03f), FLinearColor(0.24f, 0.27f, 0.28f), false);
    }

    const float ShowcaseX[] = { -3750.0f, -2300.0f, -1300.0f, -350.0f, 1450.0f, 2350.0f, 3250.0f };
    const FLinearColor ShopColors[] = {
        FLinearColor(0.85f, 0.65f, 0.29f), FLinearColor(0.78f, 0.30f, 0.25f),
        FLinearColor(0.30f, 0.55f, 0.63f), FLinearColor(0.38f, 0.58f, 0.35f),
        FLinearColor(0.70f, 0.42f, 0.27f), FLinearColor(0.34f, 0.48f, 0.63f),
        FLinearColor(0.82f, 0.70f, 0.35f)
    };
    const float OppositeShowcaseX[] = { -5150.0f, -3750.0f, -2300.0f, -1300.0f, -350.0f, 1450.0f, 3250.0f, 4650.0f };
    const FLinearColor OppositeShopColors[] = {
        FLinearColor(0.30f, 0.55f, 0.63f), FLinearColor(0.85f, 0.65f, 0.29f),
        FLinearColor(0.78f, 0.30f, 0.25f), FLinearColor(0.38f, 0.58f, 0.35f),
        FLinearColor(0.70f, 0.42f, 0.27f), FLinearColor(0.34f, 0.48f, 0.63f),
        FLinearColor(0.82f, 0.70f, 0.35f), FLinearColor(0.30f, 0.55f, 0.63f)
    };
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(MidRise); ++Index)
    {
        const FMidRiseSpec& Building = MidRise[Index];
        const float Height = Building.Height * 3.8f;
        const float Width = Building.Width * 1.0f;
        const float Depth = Building.Depth * 1.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("AdditionalMidRise_%02d"), Index + 1),
            FVector(Building.X, Building.Y, 25.0f + Height * 0.5f),
            FVector(Width / 100.0f, Depth / 100.0f, Height / 100.0f), Building.Color);
        bool bShowcaseStore = false;
        if (FMath::IsNearlyEqual(Building.Y,700.0f)) for (float X : ShowcaseX) if (FMath::IsNearlyEqual(Building.X,X)) bShowcaseStore = true;
        if (FMath::IsNearlyEqual(Building.Y,-700.0f)) for (float X : OppositeShowcaseX) if (FMath::IsNearlyEqual(Building.X,X)) bShowcaseStore = true;
        const float Outward = Building.Y >= 0.0f ? -1.0f : 1.0f;
        if (!bShowcaseStore) AddFacadeDoor(FString::Printf(TEXT("MidRiseDoor_%02d"),Index+1),Building.X,Building.Y+Outward*(Depth*0.5f+5.0f),105.0f,68.0f,160.0f,Outward,FLinearColor(0.31f,0.27f,0.23f));
        for (int32 InteriorFloor=0; InteriorFloor<5; ++InteriorFloor)
            AddFurnishedRoom(3000 + Index, InteriorFloor, FVector(Building.X,Building.Y,0.0f), Width*0.78f, Depth*0.72f,
                25.0f + Height * InteriorFloor / 5.0f, InteriorFloor==0, InteriorFloor>0, InteriorFloor<4 ? Height/5.0f : 0.0f);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseRoof_%02d"), Index + 1),
            FVector(Building.X, Building.Y, 25.0f + Height + 22.0f),
            FVector(Width * 1.08f / 100.0f, Depth * 1.08f / 100.0f, 0.40f),
            FLinearColor(0.22f, 0.26f, 0.29f), false);
        // A low four-sided parapet trims the roof edge; cosmetic only, with no collision.
        const float ParapetZ = 25.0f + Height + 45.0f;
        for (int32 Edge = -1; Edge <= 1; Edge += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseRoofParapetLong_%02d_%d"), Index + 1, Edge),
                FVector(Building.X, Building.Y + Edge * Depth * 0.52f, ParapetZ), FVector(Width * 1.06f / 100.0f,0.08f,0.16f), FLinearColor(0.48f,0.53f,0.54f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseRoofParapetShort_%02d_%d"), Index + 1, Edge),
                FVector(Building.X + Edge * Width * 0.52f, Building.Y, ParapetZ), FVector(0.08f,Depth * 1.06f / 100.0f,0.16f), FLinearColor(0.48f,0.53f,0.54f), false);
        }
        const float FacadeOutward = Building.Y >= 0.0f ? -1.0f : 1.0f;
        const float FacadeY = Building.Y + FacadeOutward * (Depth * 0.5f + 5.0f);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseTopCornice_%02d"), Index + 1),
            FVector(Building.X, FacadeY, 25.0f + Height + 47.0f), FVector((Width + 28.0f) / 100.0f, 0.10f, 0.18f), FLinearColor(0.28f, 0.33f, 0.36f), false);
        for (int32 EdgeIndex = -1; EdgeIndex <= 1; EdgeIndex += 2)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseFacadePilaster_%02d_%d"), Index + 1, EdgeIndex),
                FVector(Building.X + EdgeIndex * (Width * 0.5f - 10.0f), FacadeY, 25.0f + Height * 0.5f),
                FVector(0.14f, 0.08f, (Height - 30.0f) / 100.0f), FLinearColor(0.71f, 0.65f, 0.55f), false);
        for (int32 Floor = 1; Floor < 5; ++Floor)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseWindowBand_%02d_%02d"), Index + 1, Floor),
                FVector(Building.X, Building.Y, 25.0f + Height * Floor / 5.0f),
                FVector((Width + 22.0f) / 100.0f, (Depth + 22.0f) / 100.0f, 0.12f),
                FLinearColor(0.58f, 0.70f, 0.71f), false);
        }
        // Five repeated facade window bays add readable scale to every mid-rise without changing the massing.
        for (int32 FacadeFloor = 1; FacadeFloor < 5; ++FacadeFloor)
        {
            for (int32 Bay = -2; Bay <= 2; ++Bay)
            {
                const float WindowX = Building.X + Bay * Width * 0.18f;
                const float WindowZ = 25.0f + Height * FacadeFloor / 5.0f;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseWindowFrame_%02d_%02d_%d"), Index + 1, FacadeFloor, Bay + 3),
                    FVector(WindowX, FacadeY + FacadeOutward * 5.0f, WindowZ), FVector(Width * 0.16f / 100.0f, 0.09f, Height * 0.13f / 100.0f), FLinearColor(0.22f,0.29f,0.32f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseWindowGlass_%02d_%02d_%d"), Index + 1, FacadeFloor, Bay + 3),
                    FVector(WindowX, FacadeY + FacadeOutward * 10.0f, WindowZ), FVector(Width * 0.125f / 100.0f, 0.04f, Height * 0.10f / 100.0f), FLinearColor(0.54f,0.72f,0.75f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseWindowMullion_%02d_%02d_%d"), Index + 1, FacadeFloor, Bay + 3),
                    FVector(WindowX, FacadeY + FacadeOutward * 13.0f, WindowZ), FVector(Width * 0.018f / 100.0f, 0.025f, Height * 0.095f / 100.0f), FLinearColor(0.86f,0.88f,0.82f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseWindowTransom_%02d_%02d_%d"), Index + 1, FacadeFloor, Bay + 3),
                    FVector(WindowX, FacadeY + FacadeOutward * 13.0f, WindowZ), FVector(Width * 0.125f / 100.0f, 0.025f, Height * 0.012f / 100.0f), FLinearColor(0.86f,0.88f,0.82f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseWindowSill_%02d_%02d_%d"), Index + 1, FacadeFloor, Bay + 3),
                    FVector(WindowX, FacadeY + FacadeOutward * 14.0f, WindowZ - Height * 0.065f / 100.0f), FVector(Width * 0.18f / 100.0f, 0.12f, 0.07f), FLinearColor(0.72f,0.66f,0.55f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseWindowCanopy_%02d_%02d_%d"), Index + 1, FacadeFloor, Bay + 3),
                    FVector(WindowX, FacadeY + FacadeOutward * 18.0f, WindowZ + Height * 0.095f / 100.0f), FVector(Width * 0.19f / 100.0f, 0.18f, 0.045f), FLinearColor(0.62f,0.56f,0.46f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseWindowCanopyBracket_%02d_%02d_%d"), Index + 1, FacadeFloor, Bay + 3),
                    FVector(WindowX, FacadeY + FacadeOutward * 10.0f, WindowZ + Height * 0.078f / 100.0f), FVector(Width * 0.14f / 100.0f, 0.08f, 0.035f), FLinearColor(0.38f,0.43f,0.43f), false);
            }
        }
        // Restrained paired windows articulate both side elevations without changing the established footprint.
        for (int32 SideSign : { -1, 1 })
        {
            const float SideFaceX = Building.X + SideSign * (Width * 0.5f + 5.0f);
            for (int32 SideFloor = 1; SideFloor < 5; ++SideFloor)
            {
                const float SideWindowZ = 25.0f + Height * SideFloor / 5.0f;
                for (int32 SideBay = -1; SideBay <= 1; SideBay += 2)
                {
                    const float SideWindowY = Building.Y + SideBay * Depth * 0.22f;
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseSideWindowFrame_%02d_%02d_%d_%d"), Index + 1, SideFloor, SideSign, SideBay),
                        FVector(SideFaceX, SideWindowY, SideWindowZ), FVector(0.08f, Depth * 0.18f / 100.0f, Height * 0.13f / 100.0f), FLinearColor(0.22f,0.29f,0.32f), false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseSideWindowGlass_%02d_%02d_%d_%d"), Index + 1, SideFloor, SideSign, SideBay),
                        FVector(SideFaceX + SideSign * 4.0f, SideWindowY, SideWindowZ), FVector(0.04f, Depth * 0.14f / 100.0f, Height * 0.10f / 100.0f), FLinearColor(0.54f,0.72f,0.75f), false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseSideWindowSill_%02d_%02d_%d_%d"), Index + 1, SideFloor, SideSign, SideBay),
                        FVector(SideFaceX + SideSign * 6.0f, SideWindowY, SideWindowZ - Height * 0.055f / 100.0f), FVector(0.04f, Depth * 0.20f / 100.0f, 0.03f), FLinearColor(0.72f,0.66f,0.55f), false);
                }
            }
        }
        // A few mid-rises receive small ornamental balconies on two floors, placed only at the center bay.
        if (Index % 8 == 0)
        {
            for (int32 BalconyFloor : { 2, 4 })
            {
                const float BalconyZ = 25.0f + Height * BalconyFloor / 5.0f;
                const float BalconyY = FacadeY + FacadeOutward * 42.0f;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseBalconyDeck_%02d_%d"), Index + 1, BalconyFloor),
                    FVector(Building.X, BalconyY, BalconyZ - 8.0f), FVector(Width * 0.34f / 100.0f,0.42f,0.08f), FLinearColor(0.62f,0.58f,0.50f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseBalconyFrontRail_%02d_%d"), Index + 1, BalconyFloor),
                    FVector(Building.X, BalconyY + FacadeOutward * 20.0f, BalconyZ + 22.0f), FVector(Width * 0.34f / 100.0f,0.07f,0.38f), FLinearColor(0.34f,0.43f,0.45f), false);
                for (int32 Baluster = -2; Baluster <= 2; ++Baluster)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseBalconyBaluster_%02d_%d_%d"), Index + 1, BalconyFloor, Baluster + 3),
                        FVector(Building.X + Baluster * Width * 0.055f / 100.0f, BalconyY + FacadeOutward * 20.0f, BalconyZ + 7.0f), FVector(0.035f,0.035f,0.24f), FLinearColor(0.67f,0.73f,0.70f), false);
                for (int32 RailSide : { -1, 1 })
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseBalconySideRail_%02d_%d_%d"), Index + 1, BalconyFloor, RailSide),
                        FVector(Building.X + RailSide * Width * 0.17f / 100.0f, BalconyY - FacadeOutward * 8.0f, BalconyZ + 22.0f), FVector(0.07f,0.25f,0.38f), FLinearColor(0.34f,0.43f,0.45f), false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("MidRiseBalconyPlanter_%02d_%d"), Index + 1, BalconyFloor),
                    FVector(Building.X, BalconyY + FacadeOutward * 3.0f, BalconyZ + 3.0f), FVector(Width * 0.24f / 100.0f,0.14f,0.10f), FLinearColor(0.42f,0.30f,0.22f), false);
                for (int32 Plant = 0; Plant < 3; ++Plant)
                {
                    const float PlantX = Building.X + (Plant - 1) * Width * 0.065f;
                    AddPrimitive(SphereMesh, *FString::Printf(TEXT("MidRiseBalconyPlant_%02d_%d_%d"), Index + 1, BalconyFloor, Plant + 1),
                        FVector(PlantX, BalconyY + FacadeOutward * 5.0f, BalconyZ + 15.0f), FVector(0.11f,0.10f,0.20f), FLinearColor(0.25f,0.48f,0.31f), false);
                }
            }
        }
        int32 ShowcaseIndex = INDEX_NONE;
        if (FMath::IsNearlyEqual(Building.Y, 700.0f))
        {
            for (int32 Candidate = 0; Candidate < UE_ARRAY_COUNT(ShowcaseX); ++Candidate)
                if (FMath::IsNearlyEqual(Building.X, ShowcaseX[Candidate])) { ShowcaseIndex = Candidate; break; }
        }
        if (ShowcaseIndex != INDEX_NONE)
        {
            const float FrontY = Building.Y - Depth * 0.5f;
            const FLinearColor SignColor = ShopColors[ShowcaseIndex];
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseShopFrame_%02d"), ShowcaseIndex + 1),
                FVector(Building.X, FrontY - 5.0f, 145.0f), FVector(Width * 0.82f / 100.0f, 0.10f, 1.70f), FLinearColor(0.24f, 0.32f, 0.35f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseShopGlass_%02d"), ShowcaseIndex + 1),
                FVector(Building.X, FrontY - 11.0f, 145.0f), FVector(Width * 0.72f / 100.0f, 0.04f, 1.42f), FLinearColor(0.62f, 0.77f, 0.78f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseShopDoorFrame_%02d"), ShowcaseIndex + 1),
                FVector(Building.X, FrontY - 15.0f, 108.0f), FVector(0.70f, 0.08f, 1.50f), FLinearColor(0.16f, 0.22f, 0.24f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseShopDoorGlass_%02d"), ShowcaseIndex + 1),
                FVector(Building.X, FrontY - 20.0f, 108.0f), FVector(0.54f, 0.04f, 1.32f), FLinearColor(0.40f, 0.52f, 0.54f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseShopDoorPull_%02d"), ShowcaseIndex + 1),
                FVector(Building.X + 20.0f, FrontY - 23.0f, 109.0f), FVector(0.03f, 0.03f, 1.16f), FLinearColor(0.84f, 0.80f, 0.69f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseAwning_%02d"), ShowcaseIndex + 1),
                FVector(Building.X, FrontY - 19.0f, 245.0f), FVector(Width * 0.88f / 100.0f, 0.34f, 0.26f), SignColor, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseSign_%02d"), ShowcaseIndex + 1),
                FVector(Building.X, FrontY - 7.0f, 286.0f), FVector(Width * 0.72f / 100.0f, 0.08f, 0.28f), FLinearColor(0.93f, 0.89f, 0.78f), false);
            for (int32 Floor = 1; Floor < 5; ++Floor)
            {
                for (int32 Bay = -1; Bay <= 1; ++Bay)
                {
                    const float WindowX = Building.X + Bay * Width * 0.27f;
                    const float WindowZ = 25.0f + Height * Floor / 5.0f;
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseWindowFrame_%02d_%02d_%02d"), ShowcaseIndex + 1, Floor, Bay + 2),
                        FVector(WindowX, FrontY - 5.0f, WindowZ), FVector(0.72f, 0.10f, 0.92f), FLinearColor(0.20f, 0.26f, 0.29f), false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseWindowGlass_%02d_%02d_%02d"), ShowcaseIndex + 1, Floor, Bay + 2),
                        FVector(WindowX, FrontY - 11.0f, WindowZ), FVector(0.54f, 0.04f, 0.72f), FLinearColor(0.62f, 0.78f, 0.79f), false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseWindowMullion_%02d_%02d_%02d"), ShowcaseIndex + 1, Floor, Bay + 2),
                        FVector(WindowX, FrontY - 13.0f, WindowZ), FVector(0.04f, 0.02f, 0.68f), FLinearColor(0.84f, 0.88f, 0.84f), false);
                }
            }
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ShowcaseParapet_%02d"), ShowcaseIndex + 1),
                FVector(Building.X, FrontY - 2.0f, 25.0f + Height + 64.0f), FVector((Width + 36.0f) / 100.0f, 0.12f, 0.34f), FLinearColor(0.28f, 0.33f, 0.36f), false);
        }
        int32 OppositeIndex = INDEX_NONE;
        if (FMath::IsNearlyEqual(Building.Y, -700.0f))
        {
            for (int32 Candidate = 0; Candidate < UE_ARRAY_COUNT(OppositeShowcaseX); ++Candidate)
                if (FMath::IsNearlyEqual(Building.X, OppositeShowcaseX[Candidate])) { OppositeIndex = Candidate; break; }
        }
        if (OppositeIndex != INDEX_NONE)
        {
            const float FrontY = Building.Y + Depth * 0.5f;
            const FLinearColor SignColor = OppositeShopColors[OppositeIndex];
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeShopFrame_%02d"), OppositeIndex + 1),
                FVector(Building.X, FrontY + 5.0f, 145.0f), FVector(Width * 0.82f / 100.0f, 0.10f, 1.70f), FLinearColor(0.24f, 0.32f, 0.35f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeShopGlass_%02d"), OppositeIndex + 1),
                FVector(Building.X, FrontY + 11.0f, 145.0f), FVector(Width * 0.72f / 100.0f, 0.04f, 1.42f), FLinearColor(0.62f, 0.77f, 0.78f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeShopDoorFrame_%02d"), OppositeIndex + 1),
                FVector(Building.X, FrontY + 15.0f, 108.0f), FVector(0.70f, 0.08f, 1.50f), FLinearColor(0.16f, 0.22f, 0.24f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeShopDoorGlass_%02d"), OppositeIndex + 1),
                FVector(Building.X, FrontY + 20.0f, 108.0f), FVector(0.54f, 0.04f, 1.32f), FLinearColor(0.40f, 0.52f, 0.54f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeShopDoorPull_%02d"), OppositeIndex + 1),
                FVector(Building.X + 20.0f, FrontY + 23.0f, 109.0f), FVector(0.03f, 0.03f, 1.16f), FLinearColor(0.84f, 0.80f, 0.69f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeAwning_%02d"), OppositeIndex + 1),
                FVector(Building.X, FrontY + 19.0f, 245.0f), FVector(Width * 0.88f / 100.0f, 0.34f, 0.26f), SignColor, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeSign_%02d"), OppositeIndex + 1),
                FVector(Building.X, FrontY + 7.0f, 286.0f), FVector(Width * 0.72f / 100.0f, 0.08f, 0.28f), FLinearColor(0.93f, 0.89f, 0.78f), false);
            for (int32 Floor = 1; Floor < 5; ++Floor)
            {
                for (int32 Bay = -1; Bay <= 1; ++Bay)
                {
                    const float WindowX = Building.X + Bay * Width * 0.27f;
                    const float WindowZ = 25.0f + Height * Floor / 5.0f;
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeWindowFrame_%02d_%02d_%02d"), OppositeIndex + 1, Floor, Bay + 2),
                        FVector(WindowX, FrontY + 5.0f, WindowZ), FVector(0.72f, 0.10f, 0.92f), FLinearColor(0.20f, 0.26f, 0.29f), false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeWindowGlass_%02d_%02d_%02d"), OppositeIndex + 1, Floor, Bay + 2),
                        FVector(WindowX, FrontY + 11.0f, WindowZ), FVector(0.54f, 0.04f, 0.72f), FLinearColor(0.62f, 0.78f, 0.79f), false);
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeWindowMullion_%02d_%02d_%02d"), OppositeIndex + 1, Floor, Bay + 2),
                        FVector(WindowX, FrontY + 13.0f, WindowZ), FVector(0.04f, 0.02f, 0.68f), FLinearColor(0.84f, 0.88f, 0.84f), false);
                }
            }
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("OppositeParapet_%02d"), OppositeIndex + 1),
                FVector(Building.X, FrontY + 2.0f, 25.0f + Height + 64.0f), FVector((Width + 36.0f) / 100.0f, 0.12f, 0.34f), FLinearColor(0.28f, 0.33f, 0.36f), false);
        }
    }

    // Compact balconies on both avenue-facing rows; dimensions mirror the standalone HTML preview.
    const float BalconyX[] = { -5150.0f, -3750.0f, -2300.0f, -1300.0f, -350.0f, 1450.0f, 2350.0f, 3250.0f, 4650.0f };
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(MidRise); ++Index)
    {
        const FMidRiseSpec& Building = MidRise[Index];
        if (!FMath::IsNearlyEqual(Building.Y, 700.0f) && !FMath::IsNearlyEqual(Building.Y, -700.0f)) continue;
        bool bBalconyBuilding = false;
        for (int32 Candidate = 0; Candidate < UE_ARRAY_COUNT(BalconyX); ++Candidate)
            if (FMath::IsNearlyEqual(Building.X, BalconyX[Candidate])) { bBalconyBuilding = true; break; }
        if (!bBalconyBuilding) continue;
        const float Height = Building.Height * 3.8f;
        const float Width = Building.Width;
        const float Depth = Building.Depth;
        const float Outward = Building.Y > 0.0f ? -1.0f : 1.0f;
        const float FrontY = Building.Y + Outward * Depth * 0.5f;
        for (int32 Floor = 2; Floor <= 4; ++Floor)
        {
            const float BalconyZ = 25.0f + Height * Floor / 5.0f - 38.0f;
            const float BalconyY = FrontY + Outward * 18.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BalconySlab_%02d_%02d"), Index + 1, Floor),
                FVector(Building.X, BalconyY, BalconyZ), FVector(Width * 0.78f / 100.0f, 0.28f, 0.08f), FLinearColor(0.71f, 0.65f, 0.55f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("BalconyRail_%02d_%02d"), Index + 1, Floor),
                FVector(Building.X, BalconyY + Outward * 12.0f, BalconyZ + 28.0f), FVector(Width * 0.78f / 100.0f, 0.08f, 0.48f), FLinearColor(0.91f, 0.87f, 0.78f), false);
        }
    }

    // Avenue frontage is represented by the nearby first MidRise row.

    // Eleven substantial detached houses in the expanded residential district.
    struct FHouseSpec { float X; float Y; float Scale; FLinearColor Wall; };
    const FHouseSpec Houses[] = {
        { -4900.0f,  2825.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        { -3500.0f,  2825.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        { -1800.0f,  2825.0f, 0.84f, FLinearColor(0.70f, 0.62f, 0.48f) },
        {   100.0f,  2825.0f, 0.96f, FLinearColor(0.82f, 0.75f, 0.63f) },
        {  1900.0f,  2825.0f, 0.86f, FLinearColor(0.78f, 0.70f, 0.57f) },
        {  3500.0f,  2825.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        {  4900.0f,  2825.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -4900.0f, -3200.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        { -3500.0f, -3200.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -1800.0f, -3200.0f, 0.86f, FLinearColor(0.82f, 0.75f, 0.63f) },
        {   100.0f, -3200.0f, 0.94f, FLinearColor(0.78f, 0.70f, 0.57f) },
        {  1900.0f, -3200.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        {  3500.0f, -3200.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        {  4900.0f, -3200.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        { -4900.0f, -6350.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -3500.0f, -6350.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        { -1800.0f, -6350.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        {   100.0f, -6350.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        {  1900.0f, -6350.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        {  3500.0f, -6350.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        {  4900.0f, -6350.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        { -4900.0f, -7540.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -3500.0f, -7540.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        { -1800.0f, -7540.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        {   100.0f, -7540.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        {  1900.0f, -7540.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        {  3500.0f, -7540.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        {  4900.0f, -7540.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        { -4900.0f, -9250.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        { -3500.0f, -9250.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        { -1800.0f, -9250.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        {   100.0f, -9250.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        {  1900.0f, -9250.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        {  3500.0f, -9250.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        {  4900.0f, -9250.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -4900.0f, -10450.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        { -3500.0f, -10450.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        { -1800.0f, -10450.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        {   100.0f, -10450.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        {  1900.0f, -10450.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        {  3500.0f, -10450.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        {  4900.0f, -10450.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -7700.0f, -10450.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        { -6300.0f, -10450.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -7700.0f, -9250.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        { -6300.0f, -9250.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -7700.0f, -7540.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -6300.0f, -7540.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        { -7700.0f, -6350.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) },
        { -6300.0f, -6350.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        { -7700.0f, -3200.0f, 0.82f, FLinearColor(0.78f, 0.76f, 0.67f) },
        { -6300.0f, -3200.0f, 0.82f, FLinearColor(0.82f, 0.75f, 0.63f) },
        { -7700.0f,  2825.0f, 0.82f, FLinearColor(0.78f, 0.70f, 0.57f) },
        { -6300.0f,  2825.0f, 0.82f, FLinearColor(0.70f, 0.62f, 0.48f) }
    };
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Houses); ++Index)
    {
        const FHouseSpec& House = Houses[Index];
        const float Footprint = House.Scale * 3.8f;
        const float Height = House.Scale * 4.8f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialHouse_%02d"), Index + 1),
            FVector(House.X, House.Y, 88.0f * Height), FVector(2.6f * Footprint, 2.3f * Footprint, 1.26f * Height), House.Wall);
        AddFacadeDoor(FString::Printf(TEXT("ResidentialRearDoor_%02d"), Index + 1), House.X, House.Y + 1.15f*Footprint*100.0f, 50.0f*Height, 42.0f*Footprint, 100.0f*Height, 1.0f, FLinearColor(0.46f,0.32f,0.23f));
        AddFurnishedRoom(2000 + Index, 0, FVector(House.X,House.Y,0.0f), 2.35f*Footprint*100.0f, 2.05f*Footprint*100.0f, 25.0f * Height, false, false);
        // Two restrained sloped roof planes replace the old flat block and meet at a central ridge.
        for (int32 RoofSide = -1; RoofSide <= 1; RoofSide += 2)
        {
            const float RoofRoll = RoofSide < 0 ? 18.0f : -18.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialRoofSlope_%02d_%d"), Index + 1, RoofSide),
                FVector(House.X, House.Y + RoofSide * 0.46f * Footprint * 100.0f, 151.0f * Height),
                FVector(1.5f * Footprint, 0.94f * Footprint, 0.12f * Height), FLinearColor(0.33f, 0.27f, 0.23f), false, FRotator(0.0f, 0.0f, RoofRoll));
            for (int32 RoofCourse = 0; RoofCourse < 4; ++RoofCourse)
            {
                const float CourseOffset = -62.0f + RoofCourse * 42.0f;
                const float CourseHeight = 143.0f + (92.0f - FMath::Abs(CourseOffset)) / 92.0f * 34.0f;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialRoofCourse_%02d_%d_%d"), Index + 1, RoofSide, RoofCourse + 1),
                    FVector(House.X, House.Y + CourseOffset * Footprint, CourseHeight * Height),
                    FVector(1.36f * Footprint, 0.018f * Footprint, 0.018f * Height), FLinearColor(0.48f, 0.39f, 0.32f), false, FRotator(0.0f, 0.0f, RoofRoll));
            }
        }
        // A low stone plinth and slim front corner trims articulate the facade without changing the house volume.
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialFacadePlinth_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.16f * Footprint * 100.0f, 31.0f * Height), FVector(2.48f * Footprint,0.08f,0.10f * Height), FLinearColor(0.65f,0.61f,0.53f), false);
        for (int32 CornerSide = -1; CornerSide <= 1; CornerSide += 2)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialFacadeCornerTrim_%02d_%d"), Index + 1, CornerSide),
                FVector(House.X + CornerSide * 1.22f * Footprint * 100.0f, House.Y - 1.17f * Footprint * 100.0f, 88.0f * Height),
                FVector(0.075f * Footprint,0.10f,1.08f * Height), FLinearColor(0.89f,0.84f,0.73f), false);
        // Eave gutters and corner downspouts follow the existing roof outline.
        for (int32 EdgeIndex = 0; EdgeIndex < 2; ++EdgeIndex)
        {
            const int32 Edge = EdgeIndex == 0 ? -1 : 1;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGutter_%02d_%d"), Index + 1, Edge),
                FVector(House.X, House.Y + Edge * 94.0f * Footprint, 165.0f * Height),
                FVector(1.38f * Footprint, 0.06f * Footprint, 0.05f * Height), FLinearColor(0.29f, 0.32f, 0.31f), false);
            for (int32 CornerIndex = 0; CornerIndex < 2; ++CornerIndex)
            {
                const int32 Corner = CornerIndex == 0 ? -1 : 1;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDownspout_%02d_%d_%d"), Index + 1, Edge, Corner),
                    FVector(House.X + Corner * 70.0f * Footprint, House.Y + Edge * 94.0f * Footprint, 94.0f * Height),
                    FVector(0.05f * Footprint, 0.05f * Footprint, 1.42f * Height), FLinearColor(0.34f, 0.38f, 0.37f), false);
                const float PipeX=House.X+Corner*70.0f*Footprint,PipeY=House.Y+Edge*94.0f*Footprint;
                for(int32 ClampIndex=0;ClampIndex<2;++ClampIndex){const float ClampZ=ClampIndex==0?37.0f:92.0f;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialDownspoutClamp_%02d_%d_%d_%d"),Index+1,Edge,Corner,ClampIndex+1),FVector(PipeX,PipeY,ClampZ*Height),FVector(0.08f*Footprint,0.08f*Footprint,0.04f*Height),FLinearColor(0.52f,0.55f,0.51f),false);}
                AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialDownspoutShoe_%02d_%d_%d"),Index+1,Edge,Corner),FVector(PipeX+Corner*4.0f*Footprint,PipeY+Edge*4.0f*Footprint,9.0f*Height),FVector(0.12f*Footprint,0.12f*Footprint,0.08f*Height),FLinearColor(0.35f,0.39f,0.37f),false);
                for(int32 StoneSide=-1;StoneSide<=1;StoneSide+=2)AddPrimitive(SphereMesh,*FString::Printf(TEXT("ResidentialDownspoutSplashStone_%02d_%d_%d_%d"),Index+1,Edge,Corner,StoneSide),FVector(PipeX+StoneSide*12.0f*Footprint,PipeY+Edge*9.0f*Footprint,7.0f*Height),FVector(0.09f*Footprint,0.13f*Footprint,0.05f*Height),FLinearColor(0.47f,0.48f,0.43f),false);
                AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialDownspoutDrainPad_%02d_%d_%d"),Index+1,Edge,Corner),FVector(PipeX,PipeY+Edge*12.0f*Footprint,6.0f*Height),FVector(0.20f*Footprint,0.18f*Footprint,0.03f*Height),FLinearColor(0.55f,0.54f,0.47f),false);
            }
        }

        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWaterTank_%02d"), Index + 1),
            FVector(House.X + 38.0f * Footprint, House.Y + 42.0f * Footprint, 177.3f * Height),
            FVector(0.42f * Footprint, 0.42f * Footprint, 0.60f * Height), FLinearColor(0.39f, 0.47f, 0.48f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWaterTankLid_%02d"), Index + 1),
            FVector(House.X + 38.0f * Footprint, House.Y + 42.0f * Footprint, 207.6f * Height),
            FVector(0.48f * Footprint, 0.48f * Footprint, 0.08f * Height), FLinearColor(0.53f, 0.59f, 0.60f), false);
        // Two compact ornamental solar panels sit on each roof, offset from the tank; purely visual.
        for (int32 Solar = 0; Solar < 2; ++Solar)
        {
            const float SolarX = House.X + (-62.0f + Solar * 38.0f) * Footprint;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialRoofSolarPanel_%02d_%d"), Index + 1, Solar + 1),
                FVector(SolarX, House.Y - 18.0f * Footprint, 181.0f * Height), FVector(0.31f * Footprint,0.48f * Footprint,0.035f * Height), FLinearColor(0.16f,0.27f,0.34f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialRoofSolarCell_%02d_%d"), Index + 1, Solar + 1),
                FVector(SolarX, House.Y - 20.0f * Footprint, 183.0f * Height), FVector(0.25f * Footprint,0.40f * Footprint,0.012f * Height), FLinearColor(0.35f,0.52f,0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialRoofSolarBracket_%02d_%d"), Index + 1, Solar + 1),
                FVector(SolarX, House.Y - 17.0f * Footprint, 179.0f * Height), FVector(0.34f * Footprint,0.05f * Footprint,0.025f * Height), FLinearColor(0.52f,0.55f,0.52f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWaterTankVent_%02d"), Index + 1),
            FVector(House.X + 38.0f * Footprint, House.Y + 42.0f * Footprint, 213.2f * Height),
            FVector(0.12f * Footprint, 0.12f * Footprint, 0.04f * Height), FLinearColor(0.30f, 0.38f, 0.40f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGarage_%02d"), Index + 1),
            FVector(House.X - 1.05f * Footprint * 100.0f, House.Y - 1.27f * Footprint * 100.0f, 48.0f * Height),
            FVector(0.78f * Footprint, 0.96f * Footprint, 0.58f * Height), FLinearColor(0.68f, 0.59f, 0.46f));
        const float GarageX = House.X - 1.05f * Footprint * 100.0f;
        const float GarageY = House.Y - 1.75f * Footprint * 100.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGarageDoor_%02d"), Index + 1),
            FVector(GarageX, GarageY, 48.0f * Height), FVector(0.68f * Footprint,0.035f,0.49f * Height), FLinearColor(0.52f,0.48f,0.42f), false);
        for (int32 FrameSide : { -1, 1 })
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGarageDoorFrameSide_%02d_%d"), Index + 1, FrameSide),
                FVector(GarageX + FrameSide * 0.36f * Footprint * 100.0f, GarageY - 0.035f, 48.0f * Height), FVector(0.035f * Footprint,0.06f,0.56f * Height), FLinearColor(0.90f,0.85f,0.74f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGarageDoorFrameHeader_%02d"), Index + 1),
            FVector(GarageX, GarageY - 0.035f, 48.0f * Height + 0.27f * Height), FVector(0.75f * Footprint,0.06f,0.035f * Height), FLinearColor(0.90f,0.85f,0.74f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGarageDoorFrameSill_%02d"), Index + 1),
            FVector(GarageX, GarageY - 0.035f, 48.0f * Height - 0.27f * Height), FVector(0.75f * Footprint,0.06f,0.035f * Height), FLinearColor(0.90f,0.85f,0.74f), false);
        for (int32 GarageSlat = 1; GarageSlat <= 4; ++GarageSlat)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGarageDoorSlat_%02d_%d"), Index + 1, GarageSlat),
                FVector(GarageX, GarageY - 0.055f, 48.0f * Height + (GarageSlat - 2.5f) * 0.095f * Height), FVector(0.63f * Footprint,0.025f,0.012f * Height), FLinearColor(0.71f,0.66f,0.57f), false);
        AddPrimitive(SphereMesh, *FString::Printf(TEXT("ResidentialGarageHandle_%02d"), Index + 1),
            FVector(GarageX + 0.27f * Footprint * 100.0f, GarageY - 0.075f, 48.0f * Height), FVector(0.045f,0.035f,0.045f), FLinearColor(0.25f,0.29f,0.29f), false);
        for (int32 GarageLampSide : { -1, 1 })
        {
            const float GarageLampX = GarageX + GarageLampSide * 0.43f * Footprint * 100.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGarageSconce_%02d_%d"), Index + 1, GarageLampSide),
                FVector(GarageLampX, GarageY - 0.09f, 48.0f * Height + 0.18f * Height), FVector(0.075f,0.06f,0.16f * Height), FLinearColor(0.22f,0.27f,0.28f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialGarageSconceDiffuser_%02d_%d"), Index + 1, GarageLampSide),
                FVector(GarageLampX, GarageY - 0.13f, 48.0f * Height + 0.18f * Height), FVector(0.045f,0.025f,0.10f * Height), FLinearColor(0.91f,0.81f,0.57f), false);
        }
        for(int32 GardenBedSide=-1;GardenBedSide<=1;GardenBedSide+=2){
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialGardenPlanter_%02d_%d"),Index+1,GardenBedSide),FVector(House.X+GardenBedSide*88.0f*Footprint,House.Y-148.0f*Footprint,25.0f*Height),FVector(0.34f*Footprint,0.18f*Footprint,0.10f*Height),FLinearColor(0.40f,0.43f,0.36f),false);
            AddPrimitive(SphereMesh,*FString::Printf(TEXT("ResidentialGardenShrub_%02d_%d"),Index+1,GardenBedSide),FVector(House.X+GardenBedSide*88.0f*Footprint,House.Y-148.0f*Footprint,43.0f*Height),FVector(0.30f*Footprint,0.16f*Footprint,0.24f*Height),FLinearColor(0.19f,0.42f,0.23f),false);
            const float GardenX=House.X+GardenBedSide*88.0f*Footprint,GardenY=House.Y-148.0f*Footprint;
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialGardenBedFrontEdge_%02d_%d"),Index+1,GardenBedSide),FVector(GardenX,GardenY-17.0f*Footprint,29.0f*Height),FVector(0.38f*Footprint,0.04f*Footprint,0.05f*Height),FLinearColor(0.70f,0.65f,0.53f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialGardenBedBackEdge_%02d_%d"),Index+1,GardenBedSide),FVector(GardenX,GardenY+17.0f*Footprint,29.0f*Height),FVector(0.38f*Footprint,0.04f*Footprint,0.05f*Height),FLinearColor(0.70f,0.65f,0.53f),false);
            for(int32 FlowerSide=-1;FlowerSide<=1;FlowerSide+=2){const float FlowerX=GardenX+FlowerSide*10.0f*Footprint;const FLinearColor PetalColor=FlowerSide<0?FLinearColor(0.78f,0.57f,0.24f):FLinearColor(0.67f,0.34f,0.29f);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ResidentialGardenFlower_%02d_%d_%d"),Index+1,GardenBedSide,FlowerSide),FVector(FlowerX,GardenY-4.0f*Footprint,48.0f*Height),FVector(0.11f*Footprint,0.10f*Footprint,0.13f*Height),PetalColor,false);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ResidentialGardenFlowerCenter_%02d_%d_%d"),Index+1,GardenBedSide,FlowerSide),FVector(FlowerX,GardenY-4.0f*Footprint,59.0f*Height),FVector(0.05f*Footprint,0.05f*Footprint,0.05f*Height),FLinearColor(0.84f,0.74f,0.39f),false);}
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialPorch_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.78f * Footprint * 100.0f, 30.0f * Height),
            FVector(1.0f * Footprint, 0.64f * Footprint, 0.10f * Height), FLinearColor(0.55f, 0.44f, 0.31f));
        for (int32 PostSide = -1; PostSide <= 1; PostSide += 2)
        {
            const float PostX = House.X + PostSide * 46.0f * Footprint * 100.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialPorchPost_%02d_%d"), Index + 1, PostSide),
                FVector(PostX, House.Y - 1.78f * Footprint * 100.0f, 73.0f * Height),
                FVector(0.08f * Footprint, 0.08f * Footprint, 0.78f * Height), FLinearColor(0.93f, 0.89f, 0.81f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialPorchPostBase_%02d_%d"), Index + 1, PostSide),
                FVector(PostX, House.Y - 1.78f * Footprint * 100.0f, 35.0f * Height), FVector(0.14f * Footprint,0.14f * Footprint,0.10f * Height), FLinearColor(0.72f,0.68f,0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialPorchPostCapital_%02d_%d"), Index + 1, PostSide),
                FVector(PostX, House.Y - 1.78f * Footprint * 100.0f, 112.0f * Height), FVector(0.12f * Footprint,0.12f * Footprint,0.08f * Height), FLinearColor(0.72f,0.68f,0.59f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialPorchCanopy_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.78f * Footprint * 100.0f, 119.0f * Height),
            FVector(1.26f * Footprint, 0.70f * Footprint, 0.10f * Height), FLinearColor(0.33f, 0.27f, 0.23f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialPorchCanopyTrim_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.81f * Footprint * 100.0f, 113.0f * Height),
            FVector(1.12f * Footprint, 0.63f * Footprint, 0.03f * Height), FLinearColor(0.72f, 0.59f, 0.36f), false);
        // Freestanding decorative mailbox and raised flag, placed beside rather than in the doorway.
        const float MailboxX=House.X+150.0f*Footprint,MailboxY=House.Y-153.0f*Footprint;
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialMailboxPost_%02d"),Index+1),FVector(MailboxX,MailboxY,40.0f*Height),FVector(0.07f*Footprint,0.07f*Footprint,0.80f*Height),FLinearColor(0.30f,0.34f,0.32f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialMailboxBody_%02d"),Index+1),FVector(MailboxX,MailboxY-5.0f*Footprint,88.0f*Height),FVector(0.42f*Footprint,0.27f*Footprint,0.30f*Height),FLinearColor(0.23f,0.30f,0.31f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialMailboxLid_%02d"),Index+1),FVector(MailboxX,MailboxY-6.0f*Footprint,105.0f*Height),FVector(0.44f*Footprint,0.29f*Footprint,0.06f*Height),FLinearColor(0.40f,0.45f,0.46f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialMailboxSlot_%02d"),Index+1),FVector(MailboxX,MailboxY-20.0f*Footprint,88.0f*Height),FVector(0.24f*Footprint,0.03f*Footprint,0.04f*Height),FLinearColor(0.10f,0.15f,0.16f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialMailboxFlagRod_%02d"),Index+1),FVector(MailboxX+25.0f*Footprint,MailboxY+8.0f*Footprint,99.0f*Height),FVector(0.03f*Footprint,0.03f*Footprint,0.24f*Height),FLinearColor(0.68f,0.30f,0.25f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialMailboxFlag_%02d"),Index+1),FVector(MailboxX+25.0f*Footprint,MailboxY+8.0f*Footprint,111.0f*Height),FVector(0.18f*Footprint,0.03f*Footprint,0.12f*Height),FLinearColor(0.78f,0.30f,0.24f),false);
        // Low marker lights flank the stepping stones, not the walkable centerline.
        for(int32 PathLightSide=-1;PathLightSide<=1;PathLightSide+=2){const float LightX=House.X+PathLightSide*57.0f*Footprint,LightY=House.Y-238.0f*Footprint;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialPathBollard_%02d_%d"),Index+1,PathLightSide),FVector(LightX,LightY,28.0f*Height),FVector(0.09f*Footprint,0.09f*Footprint,0.56f*Height),FLinearColor(0.24f,0.28f,0.27f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialPathBollardDiffuser_%02d_%d"),Index+1,PathLightSide),FVector(LightX,LightY,57.0f*Height),FVector(0.16f*Footprint,0.16f*Footprint,0.06f*Height),FLinearColor(0.82f,0.73f,0.52f),false);}
        // Three inset stepping stones connect the doorstep to the front edge of the yard.
        const float PathOffsets[] = { -211.0f, -231.0f, -251.0f };
        for (int32 StoneIndex = 0; StoneIndex < UE_ARRAY_COUNT(PathOffsets); ++StoneIndex)
        {
            const FLinearColor StoneColor = StoneIndex == 1 ? FLinearColor(0.65f, 0.61f, 0.54f) : FLinearColor(0.72f, 0.68f, 0.60f);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialEntryPaver_%02d_%02d"), Index + 1, StoneIndex + 1),
                FVector(House.X, House.Y + PathOffsets[StoneIndex] * Footprint, 12.0f * Height),
                FVector(0.40f * Footprint, 0.18f * Footprint, 0.05f * Height), StoneColor, false);
        }

        // Short, low hedge sections line the lawn sides and keep the driveway/walk openings unobstructed.
        for(int32 HedgeSide=-1;HedgeSide<=1;HedgeSide+=2)for(int32 HedgePart=-1;HedgePart<=1;HedgePart+=2){const float HedgeX=House.X+HedgeSide*115.0f*Footprint,HedgeY=House.Y-148.0f*Footprint+HedgePart*24.0f*Footprint;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialFrontHedgeSegment_%02d_%d_%d"),Index+1,HedgeSide,HedgePart),FVector(HedgeX,HedgeY,26.0f*Height),FVector(0.14f*Footprint,0.22f*Footprint,0.24f*Height),FLinearColor(0.25f,0.41f,0.28f),false);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ResidentialFrontHedgeCap_%02d_%d_%d"),Index+1,HedgeSide,HedgePart),FVector(HedgeX,HedgeY,39.0f*Height),FVector(0.18f*Footprint,0.25f*Footprint,0.11f*Height),FLinearColor(0.31f,0.50f,0.32f),false);}
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialFrontYard_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.48f * Footprint * 100.0f, 14.0f * Height),
            FVector(2.4f * Footprint, 1.0f * Footprint, 0.18f * Height), Green, false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialBackYard_%02d"), Index + 1),
            FVector(House.X, House.Y + 1.10f * Footprint * 100.0f, 12.0f * Height),
            FVector(1.2f * Footprint, 1.2f * Footprint, 0.14f * Height), Green, false);
        // A slim stepping-stone path links the rear doorway and laundry area.
        const float BackyardPaverOffsets[] = { 38.0f, 62.0f, 86.0f, 110.0f };
        for(int32 PaverIndex=0;PaverIndex<UE_ARRAY_COUNT(BackyardPaverOffsets);++PaverIndex){const FLinearColor PaverColor=(PaverIndex%2)==0?FLinearColor(0.72f,0.68f,0.60f):FLinearColor(0.65f,0.61f,0.53f);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialBackyardPaver_%02d_%02d"),Index+1,PaverIndex+1),FVector(House.X,House.Y+BackyardPaverOffsets[PaverIndex]*Footprint,15.0f*Height),FVector(0.34f*Footprint,0.22f*Footprint,0.05f*Height),PaverColor,false);}
        // A compact clothesline appears in selected rear yards, well away from access paths.
        if((Index%4)==0){const float LineY=House.Y+132.0f*Footprint;
            for(int32 PostSide=-1;PostSide<=1;PostSide+=2){const float PostX=House.X+PostSide*49.0f*Footprint;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialClotheslinePost_%02d_%d"),Index+1,PostSide),FVector(PostX,LineY,70.0f*Height),FVector(0.06f*Footprint,0.06f*Footprint,1.40f*Height),FLinearColor(0.35f,0.30f,0.22f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialClotheslinePostCap_%02d_%d"),Index+1,PostSide),FVector(PostX,LineY,143.0f*Height),FVector(0.13f*Footprint,0.13f*Footprint,0.06f*Height),FLinearColor(0.55f,0.46f,0.34f),false);}
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialClotheslineWire_%02d"),Index+1),FVector(House.X,LineY,132.0f*Height),FVector(1.00f*Footprint,0.024f*Footprint,0.024f*Height),FLinearColor(0.55f,0.56f,0.52f),false);
            const FLinearColor LaundryColors[]={FLinearColor(0.72f,0.63f,0.45f),FLinearColor(0.27f,0.43f,0.52f),FLinearColor(0.62f,0.32f,0.24f),FLinearColor(0.78f,0.79f,0.74f)};
            for(int32 Item=0;Item<4;++Item){const float ItemX=House.X+(-32.0f+Item*21.0f)*Footprint;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialClotheslineGarment_%02d_%d"),Index+1,Item+1),FVector(ItemX,LineY-3.0f*Footprint,104.0f*Height),FVector(0.15f*Footprint,0.03f*Footprint,0.42f*Height),LaundryColors[Item],false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialClotheslinePeg_%02d_%d"),Index+1,Item+1),FVector(ItemX,LineY-5.0f*Footprint,114.0f*Height),FVector(0.08f*Footprint,0.02f*Footprint,0.03f*Height),FLinearColor(0.39f,0.35f,0.28f),false);}
            const float BasketX=House.X-72.0f*Footprint,BasketY=LineY+28.0f*Footprint;
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialLaundryBasket_%02d"),Index+1),FVector(BasketX,BasketY,18.0f*Height),FVector(0.32f*Footprint,0.28f*Footprint,0.36f*Height),FLinearColor(0.61f,0.50f,0.33f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialLaundryBasketRim_%02d"),Index+1),FVector(BasketX,BasketY,37.0f*Height),FVector(0.35f*Footprint,0.30f*Footprint,0.05f*Height),FLinearColor(0.78f,0.67f,0.43f),false);
            for(int32 Fold=0;Fold<3;++Fold){const FLinearColor FoldColor=Fold==0?FLinearColor(0.70f,0.68f,0.61f):Fold==1?FLinearColor(0.31f,0.43f,0.52f):FLinearColor(0.63f,0.37f,0.29f);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialFoldedLaundry_%02d_%d"),Index+1,Fold+1),FVector(BasketX+(-9.0f+Fold*9.0f)*Footprint,BasketY-2.0f*Footprint,(42.0f+(Fold%2)*4.0f)*Height),FVector(0.08f*Footprint,0.22f*Footprint,0.09f*Height),FoldColor,false);}
            const float PegBasketX=House.X+70.0f*Footprint;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialClothespinBasket_%02d"),Index+1),FVector(PegBasketX,BasketY,10.0f*Height),FVector(0.22f*Footprint,0.20f*Footprint,0.20f*Height),FLinearColor(0.42f,0.34f,0.23f),false);
            for(int32 Peg=0;Peg<5;++Peg)AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialClothespin_%02d_%d"),Index+1,Peg+1),FVector(PegBasketX+(-8.0f+Peg*4.0f)*Footprint,BasketY,22.0f*Height),FVector(0.024f*Footprint,0.07f*Footprint,0.11f*Height),FLinearColor(0.75f,0.64f,0.40f),false);
        }
        // Every third house has a small decorative (nonfunctional) rain barrel behind its side yard.
        if((Index+1)%3==0){const float BarrelX=House.X+150.0f*Footprint,BarrelY=House.Y+96.0f*Footprint;
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelStand_%02d"),Index+1),FVector(BarrelX,BarrelY,6.0f*Height),FVector(0.42f*Footprint,0.42f*Footprint,0.12f*Height),FLinearColor(0.38f,0.34f,0.27f),false);
            for(int32 StandX=-1;StandX<=1;StandX+=2)for(int32 StandY=-1;StandY<=1;StandY+=2)AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelStandFoot_%02d_%d_%d"),Index+1,StandX,StandY),FVector(BarrelX+StandX*14.0f*Footprint,BarrelY+StandY*14.0f*Footprint,4.0f*Height),FVector(0.08f*Footprint,0.08f*Footprint,0.08f*Height),FLinearColor(0.32f,0.29f,0.23f),false);
            AddPrimitive(CylinderMesh,*FString::Printf(TEXT("ResidentialRainBarrel_%02d"),Index+1),FVector(BarrelX,BarrelY,31.0f*Height),FVector(0.18f*Footprint,0.18f*Footprint,0.62f*Height),FLinearColor(0.44f,0.34f,0.23f),false);
            for(int32 BandIndex=0;BandIndex<2;++BandIndex){const float BandZ=BandIndex==0?12.0f:50.0f;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelBand_%02d_%d"),Index+1,BandIndex+1),FVector(BarrelX,BarrelY,BandZ*Height),FVector(0.38f*Footprint,0.38f*Footprint,0.05f*Height),FLinearColor(0.27f,0.23f,0.19f),false);}
            AddPrimitive(CylinderMesh,*FString::Printf(TEXT("ResidentialRainBarrelLid_%02d"),Index+1),FVector(BarrelX,BarrelY,64.0f*Height),FVector(0.19f*Footprint,0.19f*Footprint,0.05f*Height),FLinearColor(0.63f,0.54f,0.40f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelConnector_%02d"),Index+1),FVector(BarrelX-40.0f*Footprint,BarrelY-2.0f*Footprint,68.0f*Height),FVector(0.44f*Footprint,0.05f*Footprint,0.05f*Height),FLinearColor(0.35f,0.38f,0.36f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelConnectorElbow_%02d"),Index+1),FVector(BarrelX-62.0f*Footprint,BarrelY-2.0f*Footprint,65.0f*Height),FVector(0.05f*Footprint,0.05f*Footprint,0.12f*Height),FLinearColor(0.35f,0.38f,0.36f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelOverflowOutlet_%02d"),Index+1),FVector(BarrelX+15.0f*Footprint,BarrelY+16.0f*Footprint,56.0f*Height),FVector(0.05f*Footprint,0.24f*Footprint,0.06f*Height),FLinearColor(0.35f,0.38f,0.36f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelOverflowElbow_%02d"),Index+1),FVector(BarrelX+15.0f*Footprint,BarrelY+27.0f*Footprint,48.0f*Height),FVector(0.05f*Footprint,0.05f*Footprint,0.16f*Height),FLinearColor(0.35f,0.38f,0.36f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainGardenBed_%02d"),Index+1),FVector(BarrelX+40.0f*Footprint,BarrelY+58.0f*Footprint,8.0f*Height),FVector(0.60f*Footprint,0.50f*Footprint,0.08f*Height),FLinearColor(0.47f,0.48f,0.42f),false);
            for(int32 RimSide=-1;RimSide<=1;RimSide+=2){AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainGardenRimLong_%02d_%d"),Index+1,RimSide),FVector(BarrelX+(40.0f+RimSide*28.0f)*Footprint,BarrelY+58.0f*Footprint,13.0f*Height),FVector(0.04f*Footprint,0.50f*Footprint,0.05f*Height),FLinearColor(0.64f,0.61f,0.53f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainGardenRimShort_%02d_%d"),Index+1,RimSide),FVector(BarrelX+40.0f*Footprint,BarrelY+(58.0f+RimSide*23.0f)*Footprint,13.0f*Height),FVector(0.60f*Footprint,0.04f*Footprint,0.05f*Height),FLinearColor(0.64f,0.61f,0.53f),false);}
            for(int32 PebbleSide=-1;PebbleSide<=1;PebbleSide+=2)for(int32 PebbleEnd=-1;PebbleEnd<=1;PebbleEnd+=2)AddPrimitive(SphereMesh,*FString::Printf(TEXT("ResidentialRainGardenPebble_%02d_%d_%d"),Index+1,PebbleSide,PebbleEnd),FVector(BarrelX+(40.0f+PebbleSide*26.0f)*Footprint,BarrelY+(58.0f+PebbleEnd*18.0f)*Footprint,13.0f*Height),FVector(0.09f*Footprint,0.08f*Footprint,0.06f*Height),FLinearColor(0.63f,0.60f,0.52f),false);
            for(int32 Reed=0;Reed<3;++Reed){const FLinearColor ReedColor=Reed==0?FLinearColor(0.34f,0.47f,0.28f):Reed==1?FLinearColor(0.42f,0.53f,0.31f):FLinearColor(0.47f,0.57f,0.34f);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ResidentialRainGardenPlant_%02d_%d"),Index+1,Reed+1),FVector(BarrelX+(28.0f+Reed*12.0f)*Footprint,BarrelY+58.0f*Footprint,24.0f*Height),FVector(0.06f*Footprint,0.07f*Footprint,0.18f*Height),ReedColor,false);}
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelLevelWindow_%02d"),Index+1),FVector(BarrelX+8.0f*Footprint,BarrelY-21.0f*Footprint,39.0f*Height),FVector(0.22f*Footprint,0.03f*Footprint,0.25f*Height),FLinearColor(0.36f,0.56f,0.58f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelLabel_%02d"),Index+1),FVector(BarrelX-20.0f*Footprint,BarrelY-23.0f*Footprint,18.0f*Height),FVector(0.10f*Footprint,0.03f*Footprint,0.18f*Height),FLinearColor(0.76f,0.68f,0.48f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialRainBarrelSpigot_%02d"),Index+1),FVector(BarrelX+20.0f*Footprint,BarrelY-4.0f*Footprint,22.0f*Height),FVector(0.24f*Footprint,0.05f*Footprint,0.05f*Height),FLinearColor(0.45f,0.34f,0.21f),false);}
        // Roof ridge cap and chimney stay inside the existing roof silhouette.
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialRoofRidge_%02d"), Index + 1),
            FVector(House.X, House.Y, 178.0f * Height),
            FVector(1.40f * Footprint, 0.10f, 0.08f * Height), FLinearColor(0.42f, 0.32f, 0.25f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialChimney_%02d"), Index + 1),
            FVector(House.X + 0.55f * Footprint * 100.0f, House.Y + 0.36f * Footprint * 100.0f, 194.0f * Height),
            FVector(0.26f * Footprint, 0.24f * Footprint, 0.40f * Height), FLinearColor(0.55f, 0.46f, 0.40f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialChimneyCap_%02d"), Index + 1),
            FVector(House.X + 0.55f * Footprint * 100.0f, House.Y + 0.36f * Footprint * 100.0f, 216.0f * Height),
            FVector(0.32f * Footprint, 0.30f * Footprint, 0.08f * Height), FLinearColor(0.37f, 0.32f, 0.28f), false);
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float SideX = House.X + Side * 1.33f * Footprint * 100.0f;
            const float SideY = House.Y + 0.08f * Footprint * 100.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialSideWindowFrame_%02d_%d"), Index + 1, Side),
                FVector(SideX, SideY, 92.0f * Height), FVector(0.08f, 0.48f * Footprint, 0.58f * Height), FLinearColor(0.93f, 0.89f, 0.81f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialSideWindowGlass_%02d_%d"), Index + 1, Side),
                FVector(SideX + Side * 0.05f * 100.0f, SideY, 92.0f * Height), FVector(0.04f, 0.36f * Footprint, 0.44f * Height), FLinearColor(0.61f, 0.78f, 0.79f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialSideWindowCrossbar_%02d_%d"), Index + 1, Side),
                FVector(SideX + Side * 0.08f * 100.0f, SideY, 92.0f * Height), FVector(0.03f, 0.04f, 0.44f * Height), FLinearColor(0.90f, 0.88f, 0.81f), false);
        }
        // Same-size facade finish as the HTML preview: framed door, inset glazing, handle and step.
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorFrame_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.22f * Footprint * 100.0f, 55.0f * Height),
            FVector(0.58f * Footprint, 0.12f, 1.12f * Height), FLinearColor(0.93f, 0.89f, 0.81f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialFrontDoor_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.29f * Footprint * 100.0f, 55.0f * Height),
            FVector(0.46f * Footprint, 0.06f, 0.96f * Height), FLinearColor(0.46f, 0.32f, 0.23f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorGlass_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.33f * Footprint * 100.0f, 83.0f * Height),
            FVector(0.28f * Footprint, 0.03f, 0.31f * Height), FLinearColor(0.66f, 0.80f, 0.82f), false);
        for (int32 GlassEdge : { -1, 1 })
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorGlassBead_%02d_%d"), Index + 1, GlassEdge),
                FVector(House.X + GlassEdge * 0.15f * Footprint * 100.0f, House.Y - 1.35f * Footprint * 100.0f, 83.0f * Height),
                FVector(0.025f * Footprint,0.025f,0.34f * Height), FLinearColor(0.83f,0.76f,0.60f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorGlassMuntin_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.36f * Footprint * 100.0f, 83.0f * Height), FVector(0.28f * Footprint,0.025f,0.025f * Height), FLinearColor(0.83f,0.76f,0.60f), false);
        for (int32 StileSide : { -1, 1 })
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorStile_%02d_%d"), Index + 1, StileSide),
                FVector(House.X + StileSide * 0.205f * Footprint * 100.0f, House.Y - 1.34f * Footprint * 100.0f, 55.0f * Height),
                FVector(0.018f * Footprint,0.025f,0.78f * Height), FLinearColor(0.59f,0.41f,0.29f), false);
        for (int32 PanelSide : { -1, 1 })
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorLowerPanel_%02d_%d"), Index + 1, PanelSide),
                FVector(House.X + PanelSide * 0.11f * Footprint * 100.0f, House.Y - 1.34f * Footprint * 100.0f, 30.0f * Height),
                FVector(0.16f * Footprint,0.025f,0.28f * Height), FLinearColor(0.56f,0.39f,0.28f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorMidRail_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.35f * Footprint * 100.0f, 42.0f * Height), FVector(0.40f * Footprint,0.025f,0.035f * Height), FLinearColor(0.59f,0.41f,0.29f), false);
        for (int32 HingeIndex = 0; HingeIndex < 2; ++HingeIndex)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorHinge_%02d_%d"), Index + 1, HingeIndex + 1),
                FVector(House.X - 0.20f * Footprint * 100.0f, House.Y - 1.35f * Footprint * 100.0f, (HingeIndex == 0 ? 24.0f : 86.0f) * Height),
                FVector(0.055f * Footprint,0.03f,0.10f * Height), FLinearColor(0.28f,0.31f,0.30f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorHandle_%02d"), Index + 1),
            FVector(House.X + 0.15f * Footprint * 100.0f, House.Y - 1.36f * Footprint * 100.0f, 48.0f * Height),
            FVector(0.05f * Footprint, 0.03f, 0.05f * Height), FLinearColor(0.85f, 0.70f, 0.33f), false);
        for (int32 LampSide = -1; LampSide <= 1; LampSide += 2)
        {
            const float LampX = House.X + LampSide * 52.0f * Footprint * 100.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialEntrySconce_%02d_%d"), Index + 1, LampSide),
                FVector(LampX, House.Y - 1.37f * Footprint * 100.0f, 112.0f * Height), FVector(0.14f * Footprint, 0.07f, 0.18f * Height), FLinearColor(0.19f, 0.23f, 0.24f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialEntrySconceDiffuser_%02d_%d"), Index + 1, LampSide),
                FVector(LampX, House.Y - 1.41f * Footprint * 100.0f, 112.0f * Height), FVector(0.09f * Footprint, 0.04f, 0.12f * Height), FLinearColor(0.88f, 0.77f, 0.51f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialEntrySconceCap_%02d_%d"), Index + 1, LampSide),
                FVector(LampX, House.Y - 1.42f * Footprint * 100.0f, 126.0f * Height), FVector(0.10f * Footprint, 0.05f, 0.03f * Height), FLinearColor(0.40f, 0.32f, 0.23f), false);
        }
        // A numbered address plaque with two deterministic seven-segment digits.
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialAddressPlaque_%02d"), Index + 1),
            FVector(House.X - 0.47f * Footprint * 100.0f, House.Y - 1.37f * Footprint * 100.0f, 65.0f * Height),
            FVector(0.34f * Footprint, 0.05f, 0.22f * Height), FLinearColor(0.20f, 0.27f, 0.29f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialAddressFace_%02d"), Index + 1),
            FVector(House.X - 0.47f * Footprint * 100.0f, House.Y - 1.40f * Footprint * 100.0f, 65.0f * Height),
            FVector(0.24f * Footprint, 0.03f, 0.12f * Height), FLinearColor(0.86f, 0.81f, 0.69f), false);
        const int32 AddressDigits[2] = { (Index + 1) / 10, (Index + 1) % 10 };
        const TCHAR* SegmentNames[10] = { TEXT("abcdef"), TEXT("bc"), TEXT("abged"), TEXT("abgcd"), TEXT("fgbc"), TEXT("afgcd"), TEXT("afgecd"), TEXT("abc"), TEXT("abcdefg"), TEXT("abfgcd") };
        for (int32 DigitIndex = 0; DigitIndex < 2; ++DigitIndex)
        {
            const int32 Digit = AddressDigits[DigitIndex];
            const float DigitX = House.X + (DigitIndex == 0 ? -0.53f : -0.41f) * Footprint * 100.0f;
            const TCHAR* Segments = SegmentNames[Digit];
            for (int32 SegmentIndex = 0; Segments[SegmentIndex] != TEXT('\0'); ++SegmentIndex)
            {
                const TCHAR Segment = Segments[SegmentIndex];
                const bool bHorizontal = Segment == TEXT('a') || Segment == TEXT('d') || Segment == TEXT('g');
                const bool bUpper = Segment == TEXT('f') || Segment == TEXT('b');
                FVector SegmentLocation(DigitX, House.Y - 1.43f * Footprint * 100.0f, 65.0f * Height);
                FVector SegmentScale;
                if (bHorizontal)
                {
                    SegmentLocation.Z += Segment == TEXT('a') ? 4.0f * Height : (Segment == TEXT('d') ? -4.0f * Height : 0.0f);
                    SegmentScale = FVector(0.048f * Footprint, 0.02f, 0.11f * Height);
                }
                else
                {
                    SegmentLocation.X += (Segment == TEXT('f') || Segment == TEXT('e') ? -0.021f : 0.021f) * Footprint * 100.0f;
                    SegmentLocation.Z += bUpper ? 2.0f * Height : -2.0f * Height;
                    SegmentScale = FVector(0.01f * Footprint, 0.02f, 0.038f * Height);
                }
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialAddressDigit_%02d_%d_%d"), Index + 1, DigitIndex + 1, SegmentIndex + 1),
                    SegmentLocation, SegmentScale, FLinearColor(0.82f, 0.66f, 0.28f), false);
            }
        }

        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialDoorStep_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.97f * Footprint * 100.0f, 17.0f * Height),
            FVector(1.40f * Footprint, 0.38f * Footprint, 0.12f * Height), FLinearColor(0.72f, 0.68f, 0.59f), false);
        for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
        {
            const int32 Side = SideIndex == 0 ? -1 : 1;
            const float WindowX = House.X + Side * 0.75f * Footprint * 100.0f;
            const float WindowY = House.Y - 1.16f * Footprint * 100.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindow_%02d_%d"), Index + 1, Side),
                FVector(WindowX, WindowY, 92.0f * Height),
                FVector(0.38f * Footprint, 0.10f, 0.42f * Height), FLinearColor(0.39f, 0.56f, 0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowFrame_%02d_%d"), Index + 1, Side),
                FVector(WindowX, House.Y - 1.22f * Footprint * 100.0f, 92.0f * Height),
                FVector(0.50f * Footprint, 0.12f, 0.58f * Height), FLinearColor(0.93f, 0.89f, 0.81f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowGlass_%02d_%d"), Index + 1, Side),
                FVector(WindowX, House.Y - 1.29f * Footprint * 100.0f, 92.0f * Height),
                FVector(0.38f * Footprint, 0.06f, 0.44f * Height), FLinearColor(0.61f, 0.78f, 0.79f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowCrossbar_%02d_%d"), Index + 1, Side),
                FVector(WindowX, House.Y - 1.33f * Footprint * 100.0f, 92.0f * Height),
                FVector(0.03f * Footprint, 0.03f, 0.44f * Height), FLinearColor(0.90f, 0.88f, 0.81f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowHorizontalMuntin_%02d_%d"), Index + 1, Side),
                FVector(WindowX, House.Y - 1.34f * Footprint * 100.0f, 92.0f * Height), FVector(0.37f * Footprint,0.025f,0.025f * Height), FLinearColor(0.90f,0.88f,0.81f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowSill_%02d_%d"), Index + 1, Side),
                FVector(WindowX, House.Y - 1.35f * Footprint * 100.0f, 67.0f * Height),
                FVector(0.57f * Footprint, 0.24f, 0.10f * Height), FLinearColor(0.72f, 0.68f, 0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowLintel_%02d_%d"), Index + 1, Side),
                FVector(WindowX, House.Y - 1.25f * Footprint * 100.0f, 126.0f * Height), FVector(0.56f * Footprint,0.16f,0.065f * Height), FLinearColor(0.72f,0.68f,0.59f), false);
            for (int32 SillBracketSide : { -1, 1 })
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowSillBracket_%02d_%d_%d"), Index + 1, Side, SillBracketSide),
                    FVector(WindowX + SillBracketSide * 0.18f * Footprint * 100.0f, House.Y - 1.36f * Footprint * 100.0f, 59.0f * Height), FVector(0.05f * Footprint,0.08f,0.13f * Height), FLinearColor(0.46f,0.40f,0.33f), false);
            for (int32 ShutterSide = -1; ShutterSide <= 1; ShutterSide += 2)
            {
                const float ShutterX = WindowX + ShutterSide * 37.0f * Footprint * 100.0f;
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowShutter_%02d_%d_%d"), Index + 1, Side, ShutterSide),
                    FVector(ShutterX, House.Y - 1.29f * Footprint * 100.0f, 92.0f * Height),
                    FVector(0.12f * Footprint, 0.08f, 0.52f * Height), FLinearColor(0.50f, 0.39f, 0.28f), false);
                for (int32 Louver = -1; Louver <= 1; ++Louver)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowShutterLouver_%02d_%d_%d_%d"), Index + 1, Side, ShutterSide, Louver + 2),
                        FVector(ShutterX, House.Y - 1.33f * Footprint * 100.0f, 92.0f * Height + Louver * 12.0f * Height),
                        FVector(0.12f * Footprint, 0.05f, 0.03f * Height), FLinearColor(0.70f, 0.58f, 0.40f), false);
            }
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowFlowerBox_%02d_%d"), Index + 1, Side),
                FVector(WindowX, House.Y - 1.39f * Footprint * 100.0f, 54.0f * Height),
                FVector(0.54f * Footprint, 0.24f, 0.12f * Height), FLinearColor(0.40f, 0.31f, 0.23f), false);
            for (int32 SupportSide = -1; SupportSide <= 1; SupportSide += 2)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialWindowFlowerBoxBracket_%02d_%d_%d"), Index + 1, Side, SupportSide),
                    FVector(WindowX + SupportSide * 0.20f * Footprint * 100.0f, House.Y - 1.37f * Footprint * 100.0f, 47.0f * Height),
                    FVector(0.05f * Footprint, 0.08f, 0.16f * Height), FLinearColor(0.25f, 0.29f, 0.30f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ResidentialFrontCornice_%02d"), Index + 1),
            FVector(House.X, House.Y - 1.18f * Footprint * 100.0f, 151.0f * Height),
            FVector(2.46f * Footprint, 0.20f, 0.12f * Height), FLinearColor(0.93f, 0.89f, 0.81f), false);
    }

    // Large amusement park: static blockout attractions, rides, food/services, parking and paths.
    const FLinearColor RideRed(0.72f, 0.16f, 0.12f), RideBlue(0.10f, 0.34f, 0.54f);
    const FLinearColor RideGold(0.88f, 0.62f, 0.14f), RideCream(0.88f, 0.80f, 0.61f);
    auto AddRideBeam = [this](const FString& Name, const FVector& Start, const FVector& End,
        float Thickness, const FLinearColor& Color)
    {
        const FVector Delta = End - Start;
        AddPrimitive(CubeMesh, *Name, (Start + End) * 0.5f,
            FVector(Thickness / 100.0f, Thickness / 100.0f, Delta.Size() / 100.0f), Color, false, Delta.Rotation());
    };
    // Park entrance arch, ticket booths and turnstile row.
    AddPrimitive(CubeMesh, TEXT("AmusementParkEntryArch"), FVector(0.0f, 5850.0f, 300.0f),
        FVector(44.0f, 1.6f, 0.50f), RideRed, false);
    for (int32 Booth = 0; Booth < 4; ++Booth)
    {
        const float X = -1800.0f + Booth * 1200.0f;
        const FLinearColor BoothColor = (Booth % 2 == 0) ? RideGold : RideBlue;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkTicketBooth_%02d"), Booth + 1),
            FVector(X, 5700.0f, 260.0f), FVector(6.0f, 3.0f, 5.2f), BoothColor);
        AddFurnishedRoom(7000 + Booth, 0, FVector(X, 5700.0f, 0.0f), 420.0f, 240.0f, 0.0f, true, false);
    }
    for (int32 Gate = -5; Gate <= 5; ++Gate)
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkTurnstile_%02d"), Gate + 6),
            FVector(Gate * 260.0f, 5980.0f, 75.0f), FVector(0.9f, 2.2f, 1.5f), RideGold, false);
    // Parking bays and perimeter fence around the park grounds.
    for (int32 Bay = 0; Bay < 8; ++Bay)
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkParkingBay_%02d"), Bay + 1),
            FVector(-7200.0f + Bay * 200.0f, 6500.0f, 10.0f), FVector(0.18f, 26.0f, 0.04f), White, false);
    for (int32 Fence = 0; Fence < 12; ++Fence)
    {
        const float X = -4300.0f + Fence * 780.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkFenceSouth_%02d"), Fence + 1),
            FVector(X, 4050.0f, 70.0f), FVector(0.12f, 0.12f, 1.4f), RideCream, false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkFenceNorth_%02d"), Fence + 1),
            FVector(X, 8950.0f, 70.0f), FVector(0.12f, 0.12f, 1.4f), RideCream, false);
    }
    // Ferris wheel with radial spokes and gondola pods.
    const FVector WheelHub(-2450.0f, 7100.0f, 1050.0f);
    AddRideBeam(TEXT("FerrisSupportLeft"), FVector(-2730.0f,7100.0f,30.0f), WheelHub, 70.0f, RideBlue);
    AddRideBeam(TEXT("FerrisSupportRight"), FVector(-2170.0f,7100.0f,30.0f), WheelHub, 70.0f, RideBlue);
    const float WheelRadius = 760.0f;
    for (int32 Segment = 0; Segment < 16; ++Segment)
    {
        const float A0 = Segment * 2.0f * PI / 16.0f, A1 = (Segment + 1) * 2.0f * PI / 16.0f;
        const FVector P0(WheelHub.X + FMath::Cos(A0)*WheelRadius, WheelHub.Y, WheelHub.Z + FMath::Sin(A0)*WheelRadius);
        const FVector P1(WheelHub.X + FMath::Cos(A1)*WheelRadius, WheelHub.Y, WheelHub.Z + FMath::Sin(A1)*WheelRadius);
        AddRideBeam(*FString::Printf(TEXT("FerrisRim_%02d"),Segment), P0, P1, 22.0f, RideRed);
        if (Segment % 2 == 0) AddRideBeam(*FString::Printf(TEXT("FerrisSpoke_%02d"),Segment), WheelHub, P0, 14.0f, RideGold);
        AddPrimitive(SphereMesh, *FString::Printf(TEXT("FerrisGondola_%02d"),Segment),
            P0 - FVector(0.0f,0.0f,70.0f), FVector(0.95f,0.85f,1.1f), (Segment%2==0)?RideBlue:RideGold, false);
    }
    AddPrimitive(SphereMesh, TEXT("FerrisHub"), WheelHub, FVector(1.4f,1.4f,1.4f), RideGold, false);
    // Roller-coaster track, elevated supports and four blockout cars.
    const FVector Coaster[] = {
        FVector(600,6250,100), FVector(900,6250,500), FVector(1200,6300,1100), FVector(1550,6350,1550),
        FVector(1900,6450,800), FVector(2200,6600,250), FVector(2550,6800,650), FVector(2800,7050,1250),
        FVector(3000,7350,500), FVector(2700,7550,120), FVector(2200,7700,450), FVector(1700,7650,950),
        FVector(1250,7450,260), FVector(950,7150,100)
    };
    for (int32 Point = 0; Point < UE_ARRAY_COUNT(Coaster); ++Point)
    {
        const FVector P = Coaster[Point], Q = Coaster[(Point+1)%UE_ARRAY_COUNT(Coaster)];
        AddRideBeam(*FString::Printf(TEXT("CoasterRail_%02d"),Point), P, Q, 36.0f, RideRed);
        AddRideBeam(*FString::Printf(TEXT("CoasterRailSecond_%02d"),Point), P+FVector(0,-70,0), Q+FVector(0,-70,0), 18.0f, RideGold);
        AddRideBeam(*FString::Printf(TEXT("CoasterSupport_%02d"),Point), FVector(P.X,P.Y,22), P, 18.0f, RideBlue);
    }
    for (int32 Car = 0; Car < 4; ++Car)
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("CoasterCar_%02d"),Car+1), FVector(1100+Car*95,6400+Car*25,560),
            FVector(1.1f,0.9f,0.95f), (Car%2==0)?RideRed:RideGold);
    // Drop tower, observation capsule, pirate ship and carousel.
    AddPrimitive(CylinderMesh,TEXT("DropTowerColumn"),FVector(3150,6100,900),FVector(1.7f,1.7f,18.0f),RideBlue,false);
    AddPrimitive(CylinderMesh,TEXT("DropTowerBase"),FVector(3150,6100,95),FVector(4.2f,4.2f,1.7f),RideRed,false);
    AddPrimitive(CubeMesh,TEXT("DropTowerGondola"),FVector(3150,6100,1180),FVector(6.5f,5.2f,1.3f),RideGold,false);
    AddRideBeam(TEXT("ObservationTowerMast"),FVector(3150,7600,30),FVector(3150,7600,850),36,RideBlue);
    AddPrimitive(SphereMesh,TEXT("ObservationTowerCabin"),FVector(3150,7600,880),FVector(3.9f,3.9f,1.5f),RideBlue,false);
    AddRideBeam(TEXT("PirateShipAxle"),FVector(900,8200,260),FVector(2100,8200,260),38,RideRed);
    AddRideBeam(TEXT("PirateShipHull"),FVector(1100,8200,150),FVector(1900,8200,150),28,RideGold);
    AddRideBeam(TEXT("PirateShipBow"),FVector(1100,8200,150),FVector(1200,8200,360),22,RideGold);
    AddRideBeam(TEXT("PirateShipStern"),FVector(1900,8200,150),FVector(1800,8200,360),22,RideGold);
    AddPrimitive(CubeMesh,TEXT("SplashFlumeChannel"),FVector(800,8500,18),FVector(18,2.6f,0.30f),Water,false);
    AddPrimitive(CubeMesh,TEXT("SplashFlumeTurn"),FVector(1550,8350,18),FVector(2.6f,9.0f,0.30f),Water,false);
    AddPrimitive(CubeMesh,TEXT("SplashFlumeLift"),FVector(900,8300,60),FVector(7,4.2f,0.6f),RideBlue,false);
    AddRideBeam(TEXT("SplashFlumeLiftTrack"),FVector(900,8300,80),FVector(900,8300,680),38,RideBlue);
    AddRideBeam(TEXT("SplashFlumeDropTrack"),FVector(900,8300,680),FVector(1600,8300,160),38,RideBlue);
    AddPrimitive(SphereMesh,TEXT("SplashFlumeBoat"),FVector(1050,8500,110),FVector(2.4f,1.05f,0.95f),FLinearColor(0.42f,0.25f,0.12f),false);
    AddPrimitive(SphereMesh,TEXT("CarouselPlatform"),FVector(0,7100,25),FVector(11,11,0.4f),RideGold,false);
    AddPrimitive(SphereMesh,TEXT("CarouselRoof"),FVector(0,7100,420),FVector(9,9,1.0f),RideRed,false);
    AddPrimitive(CylinderMesh,TEXT("CarouselSpindle"),FVector(0,7100,230),FVector(0.85f,0.85f,4.3f),RideGold,false);
    for (int32 Horse=0; Horse<8; ++Horse)
    {
        const float A=Horse*2.0f*PI/8.0f, X=FMath::Cos(A)*350.0f, Y=7100.0f+FMath::Sin(A)*350.0f;
        AddPrimitive(CylinderMesh,*FString::Printf(TEXT("CarouselPillar_%02d"),Horse),FVector(X,Y,220),FVector(0.18f,0.18f,3.3f),RideCream,false);
        AddPrimitive(SphereMesh,*FString::Printf(TEXT("CarouselHorse_%02d"),Horse),FVector(X,Y,330),FVector(1.0f,0.7f,0.7f),(Horse%2==0)?RideBlue:RideGold,false);
    }
    // Bumper cars, spinning cups, family rides and playground.
    AddPrimitive(SphereMesh,TEXT("BumperCarArena"),FVector(-900,5700,30),FVector(12.0f,8.5f,0.38f),RideBlue,false);
    for (int32 Car=0;Car<8;++Car)
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("BumperCar_%02d"),Car),FVector(-1300+(Car%4)*260,5450+(Car/4)*380,70),
            FVector(1.3f,0.9f,0.7f),(Car%2==0)?RideRed:RideGold,false);
    AddPrimitive(SphereMesh,TEXT("SpinningCupsPad"),FVector(1500,5550,25),FVector(7.6f,7.6f,0.34f),RideBlue,false);
    for (int32 Cup=0;Cup<6;++Cup){const float A=Cup*2.0f*PI/6.0f;AddPrimitive(SphereMesh,*FString::Printf(TEXT("SpinningCup_%02d"),Cup),FVector(1500+FMath::Cos(A)*280,5550+FMath::Sin(A)*280,70),FVector(1.5f,1.3f,1.0f),(Cup%2==0)?RideRed:RideGold,false);}
    AddPrimitive(CubeMesh,TEXT("KidsPlayground"),FVector(3000,7900,90),FVector(8.5f,5.0f,1.8f),FLinearColor(0.78f,0.42f,0.14f),false);
    AddFurnishedRoom(8001, 0, FVector(3000.0f,7900.0f,0.0f), 640.0f, 360.0f, 0.0f, false, false);
    AddPrimitive(CubeMesh,TEXT("HauntedHouse"),FVector(-3200,7900,120),FVector(8.5f,6.0f,2.4f),FLinearColor(0.30f,0.25f,0.39f));
    AddFurnishedRoom(8002, 0, FVector(-3200.0f,7900.0f,0.0f), 640.0f, 420.0f, 0.0f, true, false);
    // Essential services, food court, toilets, medical aid, security, lockers and maintenance.
    struct FParkBuilding { float X,Y,H,W,D; FLinearColor Color; const TCHAR* Name; };
    const FParkBuilding ParkBuildings[] = {
        {-3600,5500,300,760,520,RideRed,TEXT("ParkSnackBar")},{-3600,6500,320,760,520,RideGold,TEXT("ParkFoodCourt")},
        {-3600,7500,300,760,520,RideBlue,TEXT("ParkIceCreamShop")},{3600,5400,320,800,540,RideBlue,TEXT("ParkArcade")},
        {3600,6300,290,800,540,Green,TEXT("ParkSouvenirShop")},{3600,7200,270,800,540,RideCream,TEXT("ParkRestrooms")},
        {3600,8100,300,800,540,RideRed,TEXT("ParkFirstAid")},{-4200,8700,300,900,520,RideBlue,TEXT("ParkSecurityLostAndFound")},
        {-2100,8700,280,900,520,RideGold,TEXT("ParkMaintenanceStorage")},{0,8700,290,900,520,Green,TEXT("ParkFamilyRestArea")},
        {2100,8700,280,900,520,RideGold,TEXT("ParkStrollerLockers")},{4200,8700,280,900,520,RideBlue,TEXT("ParkAccessibilityInfo")}
    };
    for (int32 Building=0;Building<UE_ARRAY_COUNT(ParkBuildings);++Building)
    {
        const FParkBuilding& P=ParkBuildings[Building];
        const float ServiceScale = 1.45f;
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkServiceBody_%02d"),Building),FVector(P.X,P.Y,P.H*0.625f),FVector(P.W*ServiceScale/100.0f,P.D*ServiceScale/100.0f,P.H*1.25f/100.0f),P.Color);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkServiceRoof_%02d"),Building),FVector(P.X,P.Y,P.H*1.25f+15.0f),
            FVector((P.W*ServiceScale+70.0f)/100.0f,(P.D*ServiceScale+70.0f)/100.0f,0.38f),FLinearColor(0.28f,0.27f,0.25f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkServiceWindow_%02d"),Building),FVector(P.X,P.Y-P.D*ServiceScale*0.5f-7.0f,P.H*0.57f),
            FVector(P.W*ServiceScale*0.38f/100.0f,0.18f,P.H*0.50f/100.0f),FLinearColor(0.65f,0.78f,0.78f),false);
        const int32 ServiceFloors = (Building==5 || Building==7 || Building==9 || Building==10 || Building==11) ? 2 : 1;
        for (int32 InteriorFloor=0; InteriorFloor<ServiceFloors; ++InteriorFloor)
            AddFurnishedRoom(6000 + Building, InteriorFloor, FVector(P.X,P.Y,0.0f), P.W*ServiceScale*0.78f, P.D*ServiceScale*0.72f,
                InteriorFloor*110.0f, Building<5, Building==8, InteriorFloor<ServiceFloors-1 ? 110.0f : 0.0f);
    }
    for (int32 Bench = 0; Bench < 5; ++Bench)
    {
        const float X = -2900.0f + Bench * 500.0f, Y = 7600.0f;
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchFrame_%02d"),Bench+1),FVector(X,Y,28),FVector(3.0f,0.72f,0.14f),FLinearColor(0.29f,0.20f,0.13f),false);
        const float LegOffsets[] = { -110.0f, 110.0f };
        for (int32 Leg=0;Leg<UE_ARRAY_COUNT(LegOffsets);++Leg)
        {
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchMetalLeg_%02d_%d"),Bench+1,Leg+1),FVector(X+LegOffsets[Leg],Y,17),FVector(0.12f,0.30f,0.34f),FLinearColor(0.22f,0.26f,0.28f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchFootPlate_%02d_%d"),Bench+1,Leg+1),FVector(X+LegOffsets[Leg],Y+14.0f,5.0f),FVector(0.26f,0.36f,0.045f),FLinearColor(0.30f,0.34f,0.35f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchLegBrace_%02d_%d"),Bench+1,Leg+1),FVector(X+LegOffsets[Leg],Y,27.0f),FVector(0.18f,0.56f,0.08f),FLinearColor(0.24f,0.28f,0.30f),false);
        }
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchUnderSeatRail_%02d"),Bench+1),FVector(X,Y,34.0f),FVector(2.60f,0.10f,0.08f),FLinearColor(0.26f,0.30f,0.31f),false);
        const float SlatOffsets[] = { -27.0f,-9.0f,9.0f,27.0f };
        for (int32 Slat=0;Slat<UE_ARRAY_COUNT(SlatOffsets);++Slat)
        {
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchSeatSlat_%02d_%d"),Bench+1,Slat+1),FVector(X,Y+SlatOffsets[Slat],43),FVector(2.88f,0.04f,0.03f),FLinearColor(0.64f,0.50f,0.34f),false);
            for (int32 End=0;End<2;++End)
            {
                const float BoltX = X + (End == 0 ? -132.0f : 132.0f);
                AddPrimitive(SphereMesh,*FString::Printf(TEXT("ParkBenchSeatBolt_%02d_%d_%d"),Bench+1,Slat+1,End+1),FVector(BoltX,Y+SlatOffsets[Slat],47),FVector(0.045f,0.045f,0.035f),FLinearColor(0.72f,0.70f,0.61f),false);
            }
        }
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchBackrest_%02d"),Bench+1),FVector(X,Y-48,84),FVector(2.88f,0.08f,0.46f),FLinearColor(0.38f,0.27f,0.18f),false);
        const float ArmOffsets[] = { -143.0f,143.0f };
        for (int32 Arm=0;Arm<UE_ARRAY_COUNT(ArmOffsets);++Arm)
        {
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchArmSupport_%02d_%d"),Bench+1,Arm+1),FVector(X+ArmOffsets[Arm],Y,60),FVector(0.10f,0.64f,0.10f),FLinearColor(0.22f,0.26f,0.28f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkBenchArmrest_%02d_%d"),Bench+1,Arm+1),FVector(X+ArmOffsets[Arm],Y,68),FVector(0.28f,0.68f,0.06f),FLinearColor(0.50f,0.38f,0.27f),false);
        }
    }
    for(int32 Tree=0;Tree<7;++Tree){const float X=-3800.0f+Tree*1200.0f;AddPrimitive(CylinderMesh,*FString::Printf(TEXT("ParkTreeTrunk_%02d"),Tree),FVector(X,8700,85),FVector(0.25f,0.25f,1.6f),Trunk,false);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ParkTreeCrown_%02d"),Tree),FVector(X,8700,210),FVector(1.4f,1.4f,1.7f),Green,false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkTreeBranchL_%02d"),Tree),FVector(X-48,8660,125),FVector(0.16f,0.8f,0.16f),Trunk,false,FRotator(0,0,-28));AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkTreeBranchR_%02d"),Tree),FVector(X+48,8740,135),FVector(0.14f,0.8f,0.14f),Trunk,false,FRotator(0,0,28));AddPrimitive(SphereMesh,*FString::Printf(TEXT("ParkTreeLeafClusterL_%02d"),Tree),FVector(X-58,8660,164),FVector(0.82f,0.74f,0.94f),FLinearColor(0.27f,0.51f,0.30f),false);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ParkTreeLeafClusterR_%02d"),Tree),FVector(X+58,8740,174),FVector(0.86f,0.72f,0.98f),FLinearColor(0.30f,0.54f,0.32f),false);}

    // Static decorative drinking fountain near the rest area; this is not an operational water source.
    const float FountainX = 0.0f, FountainY = 7900.0f;
    AddPrimitive(CubeMesh, TEXT("ParkFountainFooting"), FVector(FountainX,FountainY,8.0f), FVector(0.82f,0.82f,0.12f), FLinearColor(0.45f,0.48f,0.45f), false);
    AddPrimitive(CubeMesh, TEXT("ParkFountainPedestal"), FVector(FountainX,FountainY,48.0f), FVector(0.34f,0.34f,0.72f), FLinearColor(0.50f,0.57f,0.55f), false);
    AddPrimitive(CubeMesh, TEXT("ParkFountainBasin"), FVector(FountainX,FountainY,92.0f), FVector(0.78f,0.68f,0.14f), FLinearColor(0.58f,0.65f,0.62f), false);
    AddPrimitive(CubeMesh, TEXT("ParkFountainBowl"), FVector(FountainX,FountainY,103.0f), FVector(0.54f,0.44f,0.035f), FLinearColor(0.20f,0.37f,0.40f), false);
    AddPrimitive(CubeMesh, TEXT("ParkFountainSpout"), FVector(FountainX,FountainY-28.0f,118.0f), FVector(0.18f,0.05f,0.05f), FLinearColor(0.31f,0.38f,0.38f), false);
    AddPrimitive(SphereMesh, TEXT("ParkFountainButton"), FVector(FountainX+18.0f,FountainY-34.0f,114.0f), FVector(0.045f,0.025f,0.045f), FLinearColor(0.76f,0.79f,0.72f), false);

    // Seven park-path lanterns add a readable nighttime route, distributed across the existing north promenade.
    const float ParkPathLampXs[] = { -3600.0f, -2400.0f, -1200.0f, 0.0f, 1200.0f, 2400.0f, 3600.0f };
    for (int32 LampIndex = 0; LampIndex < UE_ARRAY_COUNT(ParkPathLampXs); ++LampIndex)
    {
        const float X = ParkPathLampXs[LampIndex], Y = 8250.0f;
        AddPrimitive(CylinderMesh, *FString::Printf(TEXT("ParkPathLampPole_%02d"), LampIndex + 1), FVector(X, Y, 145.0f), FVector(0.12f, 0.12f, 2.9f), FLinearColor(0.24f, 0.28f, 0.29f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathLampCap_%02d"), LampIndex + 1), FVector(X, Y, 292.0f), FVector(0.38f, 0.34f, 0.12f), FLinearColor(0.35f, 0.40f, 0.40f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathLampDiffuser_%02d"), LampIndex + 1), FVector(X, Y, 282.0f), FVector(0.28f, 0.24f, 0.06f), FLinearColor(0.96f, 0.84f, 0.61f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathLampBase_%02d"), LampIndex + 1), FVector(X, Y, 12.0f), FVector(0.32f,0.32f,0.18f), FLinearColor(0.31f,0.36f,0.37f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathLampReflector_%02d"), LampIndex + 1), FVector(X, Y, 78.0f), FVector(0.14f,0.14f,0.06f), FLinearColor(0.89f,0.73f,0.41f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathLampAccessPanel_%02d"), LampIndex + 1), FVector(X+10.0f,Y-10.0f,38.0f), FVector(0.07f,0.035f,0.18f), FLinearColor(0.17f,0.22f,0.24f), false);
        const FVector ParkCenter(0.0f, 6500.0f * 5.0f, 0.0f);
        const FVector LampWorld = ParkCenter + (FVector(X * 3.2f, Y * 5.0f, 270.0f) - ParkCenter) * 1.7f;
        AddNightLight(*FString::Printf(TEXT("ParkPathNightLight_%02d"), LampIndex + 1), LampWorld, 2500.0f, 720.0f);
    }
    // Small recycling stations sit in the path verge at alternating lamps, away from the benches and clear route.
    for (int32 Station = 0; Station < 4; ++Station)
    {
        const float X = -3000.0f + Station * 2000.0f, Y = 8420.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingBase_%02d"), Station + 1), FVector(X,Y,24.0f), FVector(0.72f,0.48f,0.12f), FLinearColor(0.25f,0.29f,0.29f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingGreen_%02d"), Station + 1), FVector(X-20.0f,Y,66.0f), FVector(0.30f,0.40f,0.72f), FLinearColor(0.20f,0.42f,0.30f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingBlue_%02d"), Station + 1), FVector(X+20.0f,Y,66.0f), FVector(0.30f,0.40f,0.72f), FLinearColor(0.24f,0.39f,0.54f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingGreenLid_%02d"), Station + 1), FVector(X-20.0f,Y,106.0f), FVector(0.34f,0.44f,0.08f), FLinearColor(0.29f,0.53f,0.37f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingBlueLid_%02d"), Station + 1), FVector(X+20.0f,Y,106.0f), FVector(0.34f,0.44f,0.08f), FLinearColor(0.32f,0.50f,0.65f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingGreenSlot_%02d"), Station + 1), FVector(X-20.0f,Y-12.0f,108.0f), FVector(0.18f,0.05f,0.025f), FLinearColor(0.10f,0.17f,0.12f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingBlueSlot_%02d"), Station + 1), FVector(X+20.0f,Y-12.0f,108.0f), FVector(0.18f,0.05f,0.025f), FLinearColor(0.10f,0.14f,0.18f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingGreenLabel_%02d"), Station + 1), FVector(X-20.0f,Y-20.0f,72.0f), FVector(0.22f,0.025f,0.12f), FLinearColor(0.82f,0.88f,0.77f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingBlueLabel_%02d"), Station + 1), FVector(X+20.0f,Y-20.0f,72.0f), FVector(0.22f,0.025f,0.12f), FLinearColor(0.82f,0.88f,0.94f), false);
        for (int32 LidSide = -1; LidSide <= 1; LidSide += 2)
        {
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("ParkPathRecyclingGreenHinge_%02d_%d"), Station + 1, LidSide), FVector(X-20.0f+LidSide*12.0f,Y-17.0f,110.0f), FVector(0.04f,0.04f,0.05f), FLinearColor(0.30f,0.37f,0.32f), false);
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("ParkPathRecyclingBlueHinge_%02d_%d"), Station + 1, LidSide), FVector(X+20.0f+LidSide*12.0f,Y-17.0f,110.0f), FVector(0.04f,0.04f,0.05f), FLinearColor(0.35f,0.42f,0.49f), false);
        }
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingGreenHandle_%02d"), Station + 1), FVector(X-20.0f,Y-8.0f,112.0f), FVector(0.12f,0.06f,0.025f), FLinearColor(0.68f,0.79f,0.69f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ParkPathRecyclingBlueHandle_%02d"), Station + 1), FVector(X+20.0f,Y-8.0f,112.0f), FVector(0.12f,0.06f,0.025f), FLinearColor(0.72f,0.81f,0.91f), false);
    }

    // Compact neighborhood sports court and planted buffer occupy the open western park edge.
    const float ParkCourtX = -4800.0f, ParkCourtY = 7200.0f;
    AddPrimitive(CubeMesh,TEXT("ParkCourtGreenExtension"),FVector(ParkCourtX,ParkCourtY,2.0f),FVector(10.0f,15.0f,0.05f),FLinearColor(0.20f,0.39f,0.20f),false);
    AddPrimitive(CubeMesh,TEXT("ParkCourtPavement"),FVector(ParkCourtX,ParkCourtY,10.0f),FVector(8.4f,5.8f,0.12f),FLinearColor(0.34f,0.40f,0.40f),false);
    AddPrimitive(CubeMesh,TEXT("ParkCourtBoundaryLongA"),FVector(ParkCourtX,ParkCourtY-285.0f,18.0f),FVector(7.8f,0.045f,0.025f),FLinearColor(0.91f,0.87f,0.73f),false);
    AddPrimitive(CubeMesh,TEXT("ParkCourtBoundaryLongB"),FVector(ParkCourtX,ParkCourtY+285.0f,18.0f),FVector(7.8f,0.045f,0.025f),FLinearColor(0.91f,0.87f,0.73f),false);
    AddPrimitive(CubeMesh,TEXT("ParkCourtCenterLine"),FVector(ParkCourtX,ParkCourtY,18.0f),FVector(0.035f,5.7f,0.025f),FLinearColor(0.91f,0.87f,0.73f),false);
    AddPrimitive(CylinderMesh,TEXT("ParkCourtCenterCircle"),FVector(ParkCourtX,ParkCourtY,18.0f),FVector(1.05f,1.05f,0.025f),FLinearColor(0.91f,0.87f,0.73f),false);
    for(int32 End=-1;End<=1;End+=2){AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtBoundaryEnd_%d"),End),FVector(ParkCourtX+End*420.0f,ParkCourtY,18.0f),FVector(0.045f,5.7f,0.025f),FLinearColor(0.91f,0.87f,0.73f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtHoopPole_%d"),End),FVector(ParkCourtX+End*390.0f,ParkCourtY,125.0f),FVector(0.12f,0.12f,2.5f),FLinearColor(0.22f,0.27f,0.29f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtBackboard_%d"),End),FVector(ParkCourtX+End*365.0f,ParkCourtY,235.0f),FVector(0.08f,1.1f,0.72f),FLinearColor(0.81f,0.84f,0.79f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtRim_%d"),End),FVector(ParkCourtX+End*352.0f,ParkCourtY,190.0f),FVector(0.32f,0.06f,0.05f),FLinearColor(0.83f,0.48f,0.26f),false);}
    for(int32 Shrub=0;Shrub<8;++Shrub){const float SX=ParkCourtX-540.0f+(Shrub%4)*360.0f,SY=ParkCourtY+(Shrub<4?-650.0f:650.0f);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtPlanter_%02d"),Shrub+1),FVector(SX,SY,18.0f),FVector(1.15f,0.42f,0.28f),FLinearColor(0.36f,0.40f,0.34f),false);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ParkCourtShrub_%02d"),Shrub+1),FVector(SX,SY,48.0f),FVector(1.1f,0.85f,0.65f),FLinearColor(0.21f,0.43f,0.24f),false);}

    AddPrimitive(CubeMesh,TEXT("ParkCourtSquarePaving"),FVector(-4800.0f,6200.0f,12.0f),FVector(9.2f,2.6f,0.12f),FLinearColor(0.73f,0.70f,0.62f),false);
    for(int32 Paver=0;Paver<5;++Paver)AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtSquareJoint_%02d"),Paver+1),FVector(-4800.0f+(-360.0f+Paver*180.0f),6200.0f,19.0f),FVector(0.03f,2.38f,0.02f),FLinearColor(0.84f,0.80f,0.69f),false);
    for(int32 PlanterSide=-1;PlanterSide<=1;PlanterSide+=2){AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtSquarePlanter_%d"),PlanterSide),FVector(-4800.0f+PlanterSide*520.0f,6200.0f,20.0f),FVector(1.2f,2.0f,0.18f),FLinearColor(0.40f,0.44f,0.36f),false);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ParkCourtSquareShrub_%d"),PlanterSide),FVector(-4800.0f+PlanterSide*520.0f,6200.0f,46.0f),FVector(0.92f,1.2f,0.56f),FLinearColor(0.21f,0.43f,0.24f),false);}
    // Shaded pergola in the side square; all parts are decorative, non-colliding and inside park scaling scope.
    for(int32 PergolaX=-1;PergolaX<=1;PergolaX+=2)for(int32 PergolaY=-1;PergolaY<=1;PergolaY+=2){const float PX=-4800.0f+PergolaX*260.0f,PY=6200.0f+PergolaY*72.0f;AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkSquarePergolaPost_%d_%d"),PergolaX,PergolaY),FVector(PX,PY,108.0f),FVector(0.18f,0.18f,2.16f),FLinearColor(0.40f,0.32f,0.23f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkSquarePergolaCapital_%d_%d"),PergolaX,PergolaY),FVector(PX,PY,220.0f),FVector(0.32f,0.32f,0.12f),FLinearColor(0.60f,0.50f,0.33f),false);}
    AddPrimitive(CubeMesh,TEXT("ParkSquarePergolaCanopy"),FVector(-4800.0f,6200.0f,238.0f),FVector(5.6f,1.9f,0.20f),FLinearColor(0.43f,0.34f,0.23f),false);
    for(int32 PergolaSlat=0;PergolaSlat<9;++PergolaSlat)AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkSquarePergolaSlat_%02d"),PergolaSlat+1),FVector(-4800.0f,6200.0f-80.0f+PergolaSlat*20.0f,250.0f),FVector(5.4f,0.05f,0.05f),FLinearColor(0.65f,0.52f,0.34f),false);
    // Futsal goals and low flower pockets complete the court. All remain collision-free decoration.
    for(int32 GoalEnd=-1;GoalEnd<=1;GoalEnd+=2){for(int32 GoalPost=-1;GoalPost<=1;GoalPost+=2)AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtGoalPost_%d_%d"),GoalEnd,GoalPost),FVector(ParkCourtX+GoalPost*100.0f,ParkCourtY+GoalEnd*250.0f,65.0f),FVector(0.08f,0.08f,1.30f),FLinearColor(0.88f,0.88f,0.82f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtGoalCrossbar_%d"),GoalEnd),FVector(ParkCourtX,ParkCourtY+GoalEnd*250.0f,130.0f),FVector(2.08f,0.08f,0.08f),FLinearColor(0.88f,0.88f,0.82f),false);AddPrimitive(CubeMesh,*FString::Printf(TEXT("ParkCourtGoalNet_%d"),GoalEnd),FVector(ParkCourtX,ParkCourtY+GoalEnd*247.0f,66.0f),FVector(1.90f,0.04f,0.02f),FLinearColor(0.55f,0.68f,0.64f),false);}
    for(int32 Flower=0;Flower<12;++Flower){const float FX=ParkCourtX-420.0f+(Flower%6)*168.0f,FY=ParkCourtY+(Flower<6?-690.0f:690.0f);AddPrimitive(SphereMesh,*FString::Printf(TEXT("ParkCourtFlower_%02d"),Flower+1),FVector(FX,FY,36.0f),FVector(0.34f,0.34f,0.16f),Flower%3==0?FLinearColor(0.72f,0.30f,0.27f):(Flower%3==1?FLinearColor(0.86f,0.68f,0.28f):FLinearColor(0.78f,0.80f,0.72f)),false);}
    // All park primitives are now created at their final scaled transforms and registered Static.
    bScalingParkComponents = false;

    // Primitive trees add scale cues; replace with authored foliage later.
    for (int32 Index = 0; Index < 9; ++Index)
    {
        const float X = 180.0f + Index * 145.0f;
        const float Side = (Index % 2 == 0) ? 1.0f : -1.0f;
        const float Y = Side * (470.0f + (Index % 3) * 35.0f);
        AddPrimitive(CylinderMesh, *FString::Printf(TEXT("TreeTrunk_%02d"), Index + 1),
            FVector(X, Y, 70.0f), FVector(0.24f, 0.24f, 1.4f), Trunk);
        AddPrimitive(SphereMesh, *FString::Printf(TEXT("TreeCrown_%02d"), Index + 1),
            FVector(X, Y, 195.0f), FVector(1.25f, 1.15f, 1.55f), Green, false);
    }

    // Continuous front walks connect every residential lot to its nearest lower street-side sidewalk; visual-only pavers follow HTML coordinates and stop at the curb approach.
    const float HomeWalkStreetRows[]={-11350.0f,-8450.0f,-5600.0f,-4600.0f,-1800.0f,1450.0f,4200.0f,4800.0f};
    for(int32 HomeIndex=0;HomeIndex<UE_ARRAY_COUNT(Houses);++HomeIndex)
    {
        const FHouseSpec& Home=Houses[HomeIndex]; const float Footprint=Home.Scale*3.8f,StartY=Home.Y-260.0f*Footprint;
        float StreetY=-1.0e9f;
        for(float Candidate:HomeWalkStreetRows)if(Candidate<Home.Y&&Candidate>StreetY)StreetY=Candidate;
        if(StreetY<-1.0e8f)continue;
        const float SidewalkEdge=StreetY+270.0f,Span=StartY-SidewalkEdge;
        const int32 Steps=FMath::Max(1,FMath::FloorToInt(Span/130.0f));
        for(int32 Step=0;Step<Steps;++Step)
        {
            const float PY=StartY-(Step+0.5f)*Span/Steps,Width=42.0f+(Step%2)*4.0f;
            const FLinearColor Paver=(Step%3)==0?FLinearColor(0.72f,0.68f,0.58f):FLinearColor(0.76f,0.73f,0.66f);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("ResidentialStreetWalk_%02d_%02d"),HomeIndex+1,Step+1),FVector(Home.X+(Step%2?3.0f:-3.0f),PY,17.0f),FVector(Width/100.0f,FMath::Max(58.0f,Span/Steps-14.0f)/100.0f,0.045f),Paver,false);
        }
    }

    // Paired neighborhood street lamps fill the central residential corridor without occupying junction ramps.
    const float CentralLampStreetYs[] = { -11350.0f, -8450.0f, -5600.0f, -4600.0f, -1800.0f, 1450.0f, 4200.0f, 4800.0f };
    const float CentralLampXs[] = { -3500.0f, 3500.0f };
    for (int32 Row = 0; Row < UE_ARRAY_COUNT(CentralLampStreetYs); ++Row)
    {
        const float Y = CentralLampStreetYs[Row] + 330.0f;
        for (int32 Column = 0; Column < UE_ARRAY_COUNT(CentralLampXs); ++Column)
        {
            const float X = CentralLampXs[Column];
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("CentralNeighborhoodLampPole_%02d_%d"), Row + 1, Column + 1), FVector(X,Y,205.0f), FVector(0.12f,0.12f,4.1f), FLinearColor(0.23f,0.27f,0.29f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CentralNeighborhoodLampArm_%02d_%d"), Row + 1, Column + 1), FVector(X+44.0f,Y,405.0f), FVector(0.72f,0.12f,0.10f), FLinearColor(0.23f,0.27f,0.29f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CentralNeighborhoodLampHead_%02d_%d"), Row + 1, Column + 1), FVector(X+78.0f,Y,398.0f), FVector(0.48f,0.34f,0.14f), FLinearColor(0.88f,0.80f,0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CentralNeighborhoodLampLens_%02d_%d"), Row + 1, Column + 1), FVector(X+78.0f,Y,388.0f), FVector(0.36f,0.26f,0.04f), FLinearColor(0.98f,0.91f,0.72f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CentralNeighborhoodLampBase_%02d_%d"), Row + 1, Column + 1), FVector(X,Y,12.0f), FVector(0.34f,0.34f,0.20f), FLinearColor(0.31f,0.36f,0.37f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CentralNeighborhoodLampReflector_%02d_%d"), Row + 1, Column + 1), FVector(X,Y,82.0f), FVector(0.15f,0.15f,0.06f), FLinearColor(0.88f,0.72f,0.40f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("CentralNeighborhoodLampAccessPanel_%02d_%d"), Row + 1, Column + 1), FVector(X+12.0f,Y-12.0f,35.0f), FVector(0.08f,0.04f,0.20f), FLinearColor(0.17f,0.22f,0.24f), false);
            AddNightLight(*FString::Printf(TEXT("CentralNeighborhoodNightLight_%02d_%d"), Row + 1, Column + 1), FVector((X+78.0f)*3.2f,Y*5.0f,370.0f), 2600.0f, 720.0f);
        }
    }

    // Southern collector closes the whole west/east grid and extends every north-south street to it.
    const float SouthernGridXs[] = { -12600.0f, -11200.0f, -9800.0f, -8400.0f, -7000.0f, -5600.0f, -4200.0f, -2800.0f, -800.0f, 1000.0f, 2800.0f, 4200.0f, 5600.0f, 7000.0f, 8400.0f, 9800.0f, 11200.0f, 12600.0f };
    const float CollectorEndY = -12800.0f;
    for (int32 Column = 0; Column < UE_ARRAY_COUNT(SouthernGridXs); ++Column)
    {
        const float X = SouthernGridXs[Column];
        const float StartY = X >= 7000.0f ? -8450.0f : -11350.0f;
        const float CenterY = (StartY + CollectorEndY) * 0.5f;
        const float Length = FMath::Abs(CollectorEndY - StartY);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernGrid_NS_Connector_%02d"), Column + 1), FVector(X, CenterY, 28.0f), FVector(4.2f, Length / 100.0f, 0.08f), Asphalt);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernGrid_NS_Sidewalk_%02d_%d"), Column + 1, Side), FVector(X + Side * 270.0f, CenterY, 34.0f), FVector(0.9f, Length / 100.0f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernGrid_NS_Curb_%02d_%d"), Column + 1, Side), FVector(X + Side * 215.0f, CenterY, 39.0f), FVector(0.12f, Length / 100.0f, 0.18f), White, false);
        }
    }
    AddPrimitive(CubeMesh, TEXT("SouthernCollector_Road"), FVector(0.0f, CollectorEndY, 28.0f), FVector(260.0f, 4.2f, 0.08f), Asphalt);
    AddPrimitive(CubeMesh, TEXT("SouthernCollector_Sidewalk_North"), FVector(0.0f, CollectorEndY + 270.0f, 34.0f), FVector(260.0f, 0.9f, 0.14f), Concrete, false);
    AddPrimitive(CubeMesh, TEXT("SouthernCollector_Sidewalk_South"), FVector(0.0f, CollectorEndY - 270.0f, 34.0f), FVector(260.0f, 0.9f, 0.14f), Concrete, false);
    AddPrimitive(CubeMesh, TEXT("SouthernCollector_Curb_North"), FVector(0.0f, CollectorEndY + 215.0f, 39.0f), FVector(260.0f, 0.12f, 0.18f), White, false);
    AddPrimitive(CubeMesh, TEXT("SouthernCollector_Curb_South"), FVector(0.0f, CollectorEndY - 215.0f, 39.0f), FVector(260.0f, 0.12f, 0.18f), White, false);
    for (int32 Garden = 0; Garden < 6; ++Garden)
    {
        const float X = -9000.0f + Garden * 3600.0f;
        const float Side = Garden % 2 == 0 ? 1.0f : -1.0f;
        const float Y = CollectorEndY + Side * 650.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthCollectorPlanter_%02d"), Garden + 1), FVector(X,Y,34.0f), FVector(1.8f,0.82f,0.22f), FLinearColor(0.37f,0.39f,0.34f), false);
        AddPrimitive(CylinderMesh, *FString::Printf(TEXT("SouthCollectorTreeTrunk_%02d"), Garden + 1), FVector(X,Y,118.0f), FVector(0.22f,0.22f,1.7f), FLinearColor(0.25f,0.16f,0.09f), false);
        AddPrimitive(SphereMesh, *FString::Printf(TEXT("SouthCollectorTreeCrown_%02d"), Garden + 1), FVector(X,Y,260.0f), FVector(1.15f,1.05f,1.15f), FLinearColor(0.18f,0.39f,0.22f), false);
        if (Garden == 1 || Garden == 4)
        {
            const float BenchX = X + 270.0f, BenchY = Y + Side * 115.0f;
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("SouthCollectorBenchSeat_%02d"),Garden+1),FVector(BenchX,BenchY,46.0f),FVector(1.55f,0.36f,0.12f),FLinearColor(0.36f,0.25f,0.15f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("SouthCollectorBenchBack_%02d"),Garden+1),FVector(BenchX,BenchY+Side*30.0f,88.0f),FVector(1.50f,0.08f,0.52f),FLinearColor(0.46f,0.32f,0.20f),false);
            for(int32 Leg=-1;Leg<=1;Leg+=2)AddPrimitive(CubeMesh,*FString::Printf(TEXT("SouthCollectorBenchLeg_%02d_%d"),Garden+1,Leg),FVector(BenchX+Leg*112.0f,BenchY,22.0f),FVector(0.12f,0.28f,0.44f),FLinearColor(0.22f,0.27f,0.29f),false);
        }
    }
    for (int32 Lamp = 0; Lamp < 7; ++Lamp)
    {
        const float X = -10800.0f + Lamp * 3600.0f;
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("SouthCollectorLampPole_%02d_%d"), Lamp + 1, Side), FVector(X, CollectorEndY + Side * 465.0f, 235.0f), FVector(0.13f,0.13f,4.7f), FLinearColor(0.23f,0.27f,0.29f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthCollectorLampHead_%02d_%d"), Lamp + 1, Side), FVector(X, CollectorEndY + Side * 465.0f - Side * 32.0f, 475.0f), FVector(0.62f,0.34f,0.16f), FLinearColor(0.88f,0.80f,0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthCollectorLampLens_%02d_%d"), Lamp + 1, Side), FVector(X, CollectorEndY + Side * 465.0f - Side * 32.0f, 464.0f), FVector(0.48f,0.26f,0.04f), FLinearColor(0.98f,0.91f,0.72f), false);
            AddNightLight(*FString::Printf(TEXT("SouthCollectorNightLight_%02d_%d"), Lamp + 1, Side), FVector(X * 3.2f, (CollectorEndY + Side * 465.0f) * 5.0f, 440.0f), 3200.0f, 820.0f);
        }
    }
    for (int32 Dash = 0; Dash < 32; ++Dash)
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernCollector_CenterDash_%02d"), Dash + 1), FVector(-12400.0f + Dash * 800.0f, CollectorEndY, 33.0f), FVector(1.6f, 0.12f, 0.03f), Yellow, false);
    for (int32 Column = 0; Column < UE_ARRAY_COUNT(SouthernGridXs); ++Column)
    {
        const float X = SouthernGridXs[Column];
        for (int32 Stripe = -1; Stripe <= 1; ++Stripe)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernGrid_CrosswalkH_%02d_%d"), Column + 1, Stripe + 2), FVector(X + Stripe * 48.0f, CollectorEndY, 34.0f), FVector(0.22f, 3.0f, 0.04f), White, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernGrid_CrosswalkV_%02d_%d"), Column + 1, Stripe + 2), FVector(X, CollectorEndY + Stripe * 48.0f, 34.0f), FVector(3.0f, 0.22f, 0.04f), White, false);
        }
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernGrid_StopBar_%02d_%d"), Column + 1, Side), FVector(X + Side * 285.0f, CollectorEndY, 34.0f), FVector(0.08f, 3.4f, 0.04f), White, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernGrid_TactilePad_%02d_%d"), Column + 1, Side), FVector(X, CollectorEndY + Side * 245.0f, 35.0f), FVector(1.6f, 0.46f, 0.06f), FLinearColor(0.82f, 0.68f, 0.43f), false);
            for (int32 Rib = -2; Rib <= 2; ++Rib)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("SouthernGrid_TactileRib_%02d_%d_%d"), Column + 1, Side, Rib + 3), FVector(X + Rib * 22.0f, CollectorEndY + Side * 245.0f, 39.0f), FVector(0.025f, 0.38f, 0.02f), FLinearColor(0.55f, 0.42f, 0.24f), false);
        }
    }

    // Northern collector completes the opposite edge and ties into the existing amusement-park access road.
    const float NorthernGridXs[] = { -12600.0f, -11200.0f, -9800.0f, -8400.0f, -7000.0f, -5600.0f, -4200.0f, -2800.0f, -800.0f, 1000.0f, 2800.0f, 4200.0f, 5600.0f, 7000.0f, 8400.0f, 9800.0f, 11200.0f, 12600.0f };
    const float CollectorY = 5000.0f;
    for (int32 Column = 0; Column < UE_ARRAY_COUNT(NorthernGridXs); ++Column)
    {
        const float X = NorthernGridXs[Column];
        const float StartY = X < -8400.0f ? 4925.0f : 4800.0f;
        const float CenterY = (StartY + CollectorY) * 0.5f;
        const float Length = FMath::Abs(CollectorY - StartY);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernGrid_NS_Connector_%02d"), Column + 1), FVector(X, CenterY, 28.0f), FVector(4.2f, Length / 100.0f, 0.08f), Asphalt);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernGrid_NS_Sidewalk_%02d_%d"), Column + 1, Side), FVector(X + Side * 270.0f, CenterY, 34.0f), FVector(0.9f, Length / 100.0f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernGrid_NS_Curb_%02d_%d"), Column + 1, Side), FVector(X + Side * 215.0f, CenterY, 39.0f), FVector(0.12f, Length / 100.0f, 0.18f), White, false);
        }
    }
    AddPrimitive(CubeMesh, TEXT("NorthernCollector_Road"), FVector(0.0f, CollectorY, 28.0f), FVector(260.0f, 4.2f, 0.08f), Asphalt);
    AddPrimitive(CubeMesh, TEXT("NorthernCollector_Sidewalk_North"), FVector(0.0f, CollectorY + 270.0f, 34.0f), FVector(260.0f, 0.9f, 0.14f), Concrete, false);
    AddPrimitive(CubeMesh, TEXT("NorthernCollector_Sidewalk_South"), FVector(0.0f, CollectorY - 270.0f, 34.0f), FVector(260.0f, 0.9f, 0.14f), Concrete, false);
    AddPrimitive(CubeMesh, TEXT("NorthernCollector_Curb_North"), FVector(0.0f, CollectorY + 215.0f, 39.0f), FVector(260.0f, 0.12f, 0.18f), White, false);
    AddPrimitive(CubeMesh, TEXT("NorthernCollector_Curb_South"), FVector(0.0f, CollectorY - 215.0f, 39.0f), FVector(260.0f, 0.12f, 0.18f), White, false);
    // Small planted islands occupy gaps between collector lamps, set outside the marked crossing landings.
    for (int32 Garden = 0; Garden < 6; ++Garden)
    {
        const float X = -9000.0f + Garden * 3600.0f;
        const float Side = Garden % 2 == 0 ? -1.0f : 1.0f;
        const float Y = CollectorY + Side * 650.0f;
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthCollectorPlanter_%02d"), Garden + 1), FVector(X, Y, 34.0f), FVector(1.8f,0.82f,0.22f), FLinearColor(0.37f,0.39f,0.34f), false);
        AddPrimitive(CylinderMesh, *FString::Printf(TEXT("NorthCollectorTreeTrunk_%02d"), Garden + 1), FVector(X, Y, 118.0f), FVector(0.22f,0.22f,1.7f), FLinearColor(0.25f,0.16f,0.09f), false);
        AddPrimitive(SphereMesh, *FString::Printf(TEXT("NorthCollectorTreeCrown_%02d"), Garden + 1), FVector(X, Y, 260.0f), FVector(1.15f,1.05f,1.15f), FLinearColor(0.18f,0.39f,0.22f), false);
    }
    for (int32 Lamp = 0; Lamp < 7; ++Lamp)
    {
        const float X = -10800.0f + Lamp * 3600.0f;
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            const FVector P(X, CollectorY + Side * 465.0f, 0.0f);
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("NorthCollectorLampPole_%02d_%d"), Lamp + 1, Side), FVector(X, CollectorY + Side * 465.0f, 235.0f), FVector(0.13f, 0.13f, 4.7f), FLinearColor(0.23f,0.27f,0.29f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthCollectorLampHead_%02d_%d"), Lamp + 1, Side), FVector(X, CollectorY + Side * 465.0f - Side * 32.0f, 475.0f), FVector(0.62f,0.34f,0.16f), FLinearColor(0.88f,0.80f,0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthCollectorLampLens_%02d_%d"), Lamp + 1, Side), FVector(X, CollectorY + Side * 465.0f - Side * 32.0f, 464.0f), FVector(0.48f,0.26f,0.04f), FLinearColor(0.98f,0.91f,0.72f), false);
            AddNightLight(*FString::Printf(TEXT("NorthCollectorNightLight_%02d_%d"), Lamp + 1, Side), FVector(P.X * 3.2f, P.Y * 5.0f, 440.0f), 3200.0f, 820.0f);
        }
    }
    for (int32 Dash = 0; Dash < 32; ++Dash)
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernCollector_CenterDash_%02d"), Dash + 1), FVector(-12400.0f + Dash * 800.0f, CollectorY, 33.0f), FVector(1.6f, 0.12f, 0.03f), Yellow, false);
    for (int32 Column = 0; Column < UE_ARRAY_COUNT(NorthernGridXs); ++Column)
    {
        const float X = NorthernGridXs[Column];
        for (int32 Stripe = -1; Stripe <= 1; ++Stripe)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernGrid_CrosswalkH_%02d_%d"), Column + 1, Stripe + 2), FVector(X + Stripe * 48.0f, CollectorY, 34.0f), FVector(0.22f, 3.0f, 0.04f), White, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernGrid_CrosswalkV_%02d_%d"), Column + 1, Stripe + 2), FVector(X, CollectorY + Stripe * 48.0f, 34.0f), FVector(3.0f, 0.22f, 0.04f), White, false);
        }
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernGrid_StopBar_%02d_%d"), Column + 1, Side), FVector(X + Side * 285.0f, CollectorY, 34.0f), FVector(0.08f, 3.4f, 0.04f), White, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernGrid_TactilePad_%02d_%d"), Column + 1, Side), FVector(X, CollectorY + Side * 245.0f, 35.0f), FVector(1.6f, 0.46f, 0.06f), FLinearColor(0.82f, 0.68f, 0.43f), false);
            for (int32 Rib = -2; Rib <= 2; ++Rib)
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("NorthernGrid_TactileRib_%02d_%d_%d"), Column + 1, Side, Rib + 3), FVector(X + Rib * 22.0f, CollectorY + Side * 245.0f, 39.0f), FVector(0.025f, 0.38f, 0.02f), FLinearColor(0.55f, 0.42f, 0.24f), false);
        }
    }

    // Western connected neighborhood grid; its cross streets overlap the existing X=-8400 road for continuous junctions.
    const float WestGridXs[] = { -9800.0f, -11200.0f, -12600.0f };
    const float WestGridYs[] = { -11350.0f, -8450.0f, -5600.0f, -4600.0f, -1800.0f, 1450.0f, 4200.0f, 4800.0f };
    for (int32 Column = 0; Column < UE_ARRAY_COUNT(WestGridXs); ++Column)
    {
        const float X = WestGridXs[Column];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_NS_Road_%02d"), Column + 1), FVector(X, -3275.0f, 28.0f), FVector(4.2f, 164.0f, 0.08f), Asphalt);
        for (int32 LampRow = 0; LampRow < 4; ++LampRow)
        {
            const float Y = -9900.0f + LampRow * 4200.0f;
            const float Side = LampRow % 2 == 0 ? -1.0f : 1.0f;
            const float LampY = Y + Side * 465.0f;
            AddPrimitive(CylinderMesh, *FString::Printf(TEXT("WestGridLampPole_%02d_%d"), Column + 1, LampRow + 1), FVector(X + 340.0f, LampY, 235.0f), FVector(0.13f,0.13f,4.7f), FLinearColor(0.23f,0.27f,0.29f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGridLampHead_%02d_%d"), Column + 1, LampRow + 1), FVector(X + 340.0f, LampY - Side * 32.0f, 475.0f), FVector(0.62f,0.34f,0.16f), FLinearColor(0.88f,0.80f,0.59f), false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGridLampLens_%02d_%d"), Column + 1, LampRow + 1), FVector(X + 340.0f, LampY - Side * 32.0f, 464.0f), FVector(0.48f,0.26f,0.04f), FLinearColor(0.98f,0.91f,0.72f), false);
            AddNightLight(*FString::Printf(TEXT("WestGridNightLight_%02d_%d"), Column + 1, LampRow + 1), FVector((X + 340.0f) * 3.2f, LampY * 5.0f, 440.0f), 2800.0f, 760.0f);
        }
        for (int32 Dash = 0; Dash < 32; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_NS_Dash_%02d_%02d"), Column + 1, Dash + 1), FVector(X, -11100.0f + Dash * 500.0f, 33.0f), FVector(0.12f, 1.4f, 0.03f), Yellow, false);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_NS_Sidewalk_%02d_%d"), Column + 1, Side), FVector(X + Side * 270.0f, -3275.0f, 34.0f), FVector(0.9f, 164.0f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_NS_Curb_%02d_%d"), Column + 1, Side), FVector(X + Side * 215.0f, -3275.0f, 39.0f), FVector(0.12f, 164.0f, 0.18f), White, false);
        }
    }
    for (int32 Row = 0; Row < UE_ARRAY_COUNT(WestGridYs); ++Row)
    {
        const float Y = WestGridYs[Row];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_EW_Connector_%02d"), Row + 1), FVector(-10700.0f, Y, 28.0f), FVector(49.0f, 4.2f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 9; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_EW_Dash_%02d_%02d"), Row + 1, Dash + 1), FVector(-12800.0f + Dash * 500.0f, Y, 33.0f), FVector(1.5f, 0.12f, 0.03f), Yellow, false);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_EW_Sidewalk_%02d_%d"), Row + 1, Side), FVector(-10700.0f, Y + Side * 270.0f, 34.0f), FVector(49.0f, 0.9f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_EW_Curb_%02d_%d"), Row + 1, Side), FVector(-10700.0f, Y + Side * 215.0f, 39.0f), FVector(49.0f, 0.12f, 0.18f), White, false);
        }
        for (int32 Column = 0; Column < UE_ARRAY_COUNT(WestGridXs); ++Column)
        {
            const float X = WestGridXs[Column];
            for (int32 Stripe = -1; Stripe <= 1; ++Stripe)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_CrosswalkH_%02d_%02d_%d"), Row + 1, Column + 1, Stripe + 2), FVector(X + Stripe * 48.0f, Y, 34.0f), FVector(0.22f, 3.0f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_CrosswalkV_%02d_%02d_%d"), Row + 1, Column + 1, Stripe + 2), FVector(X, Y + Stripe * 48.0f, 34.0f), FVector(3.0f, 0.22f, 0.04f), White, false);
            }
            for (int32 Side = -1; Side <= 1; Side += 2)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_StopBar_%02d_%02d_%d"), Row + 1, Column + 1, Side), FVector(X + Side * 285.0f, Y, 34.0f), FVector(0.08f, 3.4f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_TactilePad_%02d_%02d_%d"), Row + 1, Column + 1, Side), FVector(X, Y + Side * 245.0f, 35.0f), FVector(1.6f, 0.46f, 0.06f), FLinearColor(0.82f, 0.68f, 0.43f), false);
                for (int32 Rib = -2; Rib <= 2; ++Rib)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("WestGrid_TactileRib_%02d_%02d_%d_%d"), Row + 1, Column + 1, Side, Rib + 3), FVector(X + Rib * 22.0f, Y + Side * 245.0f, 39.0f), FVector(0.025f, 0.38f, 0.02f), FLinearColor(0.55f, 0.42f, 0.24f), false);
            }
        }
    }

    // Eastern neighborhood extension: two connected north-south links and six local east-west streets.
    const float EastLinkXs[] = { 7000.0f, 8400.0f };
    const float EastStreetYs[] = { -8450.0f, -5600.0f, -1800.0f, 1450.0f, 4200.0f, 4800.0f };
    for (int32 Link = 0; Link < UE_ARRAY_COUNT(EastLinkXs); ++Link)
    {
        const float X = EastLinkXs[Link];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastNeighborhood_NS_Road_%02d"), Link + 1), FVector(X, -1400.0f, 28.0f), FVector(4.2f, 124.0f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 25; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastNeighborhood_NS_Dash_%02d_%02d"), Link + 1, Dash + 1), FVector(X, -7600.0f + 250.0f + Dash * 500.0f, 33.0f), FVector(0.12f, 1.4f, 0.03f), Yellow, false);
    }
    for (int32 Row = 0; Row < UE_ARRAY_COUNT(EastStreetYs); ++Row)
    {
        const float Y = EastStreetYs[Row];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastNeighborhood_EW_Road_%02d"), Row + 1), FVector(7300.0f, Y, 28.0f), FVector(34.0f, 4.2f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 5; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastNeighborhood_EW_Dash_%02d_%02d"), Row + 1, Dash + 1), FVector(6050.0f + Dash * 700.0f, Y, 33.0f), FVector(1.5f, 0.12f, 0.03f), Yellow, false);
        // Shared junction markings are generated once by the final connected-east grid below.
    }
    // Final connected eastern street grid: every north-south street intersects every east-west street.
    const float ConnectedEastXs[] = { 7000.0f, 8400.0f, 9800.0f, 11200.0f, 12600.0f };
    const float ConnectedEastYs[] = { -8450.0f, -7000.0f, -5600.0f, -3900.0f, -1800.0f, -200.0f, 1450.0f, 3300.0f, 4200.0f, 4800.0f };
    for (int32 Column = 0; Column < UE_ARRAY_COUNT(ConnectedEastXs); ++Column)
    {
        const float X = ConnectedEastXs[Column];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_NS_Road_%02d"), Column + 1), FVector(X, -1825.0f, 28.0f), FVector(4.2f, 132.5f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 26; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_NS_Dash_%02d_%02d"), Column + 1, Dash + 1), FVector(X, -8325.0f + Dash * 500.0f, 33.0f), FVector(0.12f, 1.4f, 0.03f), Yellow, false);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_NS_Sidewalk_%02d_%d"), Column + 1, Side), FVector(X + Side * 270.0f, -1825.0f, 34.0f), FVector(0.9f, 132.5f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_NS_Curb_%02d_%d"), Column + 1, Side), FVector(X + Side * 215.0f, -1825.0f, 39.0f), FVector(0.12f, 132.5f, 0.18f), White, false);
        }
    }
    for (int32 Row = 0; Row < UE_ARRAY_COUNT(ConnectedEastYs); ++Row)
    {
        const float Y = ConnectedEastYs[Row];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_EW_Road_%02d"), Row + 1), FVector(9600.0f, Y, 28.0f), FVector(82.0f, 4.2f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 16; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_EW_Dash_%02d_%02d"), Row + 1, Dash + 1), FVector(5700.0f + Dash * 500.0f, Y, 33.0f), FVector(1.5f, 0.12f, 0.03f), Yellow, false);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_EW_Sidewalk_%02d_%d"), Row + 1, Side), FVector(9600.0f, Y + Side * 270.0f, 34.0f), FVector(82.0f, 0.9f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_EW_Curb_%02d_%d"), Row + 1, Side), FVector(9600.0f, Y + Side * 215.0f, 39.0f), FVector(82.0f, 0.12f, 0.18f), White, false);
        }
        for (int32 Column = 0; Column < UE_ARRAY_COUNT(ConnectedEastXs); ++Column)
        {
            const float X = ConnectedEastXs[Column];
            for (int32 Stripe = -1; Stripe <= 1; ++Stripe)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_CrosswalkH_%02d_%02d_%d"), Row + 1, Column + 1, Stripe + 2), FVector(X + Stripe * 48.0f, Y, 34.0f), FVector(0.22f, 3.0f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_CrosswalkV_%02d_%02d_%d"), Row + 1, Column + 1, Stripe + 2), FVector(X, Y + Stripe * 48.0f, 34.0f), FVector(3.0f, 0.22f, 0.04f), White, false);
            }
            for (int32 Side = -1; Side <= 1; Side += 2)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_StopBar_%02d_%02d_%d"), Row + 1, Column + 1, Side), FVector(X + Side * 285.0f, Y, 34.0f), FVector(0.08f, 3.4f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_TactilePad_%02d_%02d_%d"), Row + 1, Column + 1, Side), FVector(X, Y + Side * 245.0f, 35.0f), FVector(1.6f, 0.46f, 0.06f), FLinearColor(0.82f, 0.68f, 0.43f), false);
                for (int32 Rib = -2; Rib <= 2; ++Rib)
                    AddPrimitive(CubeMesh, *FString::Printf(TEXT("ConnectedEast_TactileRib_%02d_%02d_%d_%d"), Row + 1, Column + 1, Side, Rib + 3), FVector(X + Rib * 22.0f, Y + Side * 245.0f, 39.0f), FVector(0.025f, 0.38f, 0.02f), FLinearColor(0.55f, 0.42f, 0.24f), false);
            }
        }
    }

    // Two added cross streets in verified open east-district blocks; coordinates mirror the HTML preview.
    const float AddedEastStreetYs[] = { -4800.0f, 2200.0f };
    const float AddedEastStreetXs[] = { 7000.0f, 8400.0f, 9800.0f, 11200.0f, 12600.0f };
    for (int32 Row = 0; Row < UE_ARRAY_COUNT(AddedEastStreetYs); ++Row)
    {
        const float Y = AddedEastStreetYs[Row];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("AddedEast_EW_Road_%02d"), Row + 1), FVector(9600.0f, Y, 28.0f), FVector(80.0f, 4.2f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 16; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("AddedEast_EW_Dash_%02d_%02d"), Row + 1, Dash + 1), FVector(5800.0f + Dash * 500.0f, Y, 33.0f), FVector(1.5f, 0.12f, 0.03f), Yellow, false);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("AddedEast_EW_Sidewalk_%02d_%d"), Row + 1, Side), FVector(9600.0f, Y + Side * 270.0f, 34.0f), FVector(80.0f, 0.9f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("AddedEast_EW_Curb_%02d_%d"), Row + 1, Side), FVector(9600.0f, Y + Side * 215.0f, 39.0f), FVector(80.0f, 0.12f, 0.18f), White, false);
        }
        for (int32 Column = 0; Column < UE_ARRAY_COUNT(AddedEastStreetXs); ++Column)
        {
            const float X = AddedEastStreetXs[Column];
            for (int32 Stripe = -1; Stripe <= 1; ++Stripe)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("AddedEast_CrosswalkH_%02d_%02d_%d"), Row + 1, Column + 1, Stripe + 2), FVector(X + Stripe * 48.0f, Y, 34.0f), FVector(0.22f, 3.0f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("AddedEast_CrosswalkV_%02d_%02d_%d"), Row + 1, Column + 1, Stripe + 2), FVector(X, Y + Stripe * 48.0f, 34.0f), FVector(3.0f, 0.22f, 0.04f), White, false);
            }
            for (int32 Side = -1; Side <= 1; Side += 2)
            {
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("AddedEast_StopBar_%02d_%02d_%d"), Row + 1, Column + 1, Side), FVector(X + Side * 285.0f, Y, 34.0f), FVector(0.08f, 3.4f, 0.04f), White, false);
                AddPrimitive(CubeMesh, *FString::Printf(TEXT("AddedEast_TactilePad_%02d_%02d_%d"), Row + 1, Column + 1, Side), FVector(X, Y + Side * 245.0f, 35.0f), FVector(1.6f, 0.46f, 0.06f), FLinearColor(0.82f, 0.68f, 0.43f), false);
            }
        }
    }

    // Further east infill: two additional north-south streets and four connected cross streets.
    const float EastInfillXs[] = { 9800.0f, 11200.0f };
    const float EastInfillYs[] = { -7000.0f, -3900.0f, -200.0f, 3300.0f };
    for (int32 Road = 0; Road < UE_ARRAY_COUNT(EastInfillXs); ++Road)
    {
        const float X = EastInfillXs[Road];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfill_NS_Road_%02d"), Road + 1), FVector(X, -2000.0f, 28.0f), FVector(4.2f, 106.0f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 20; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfill_NS_Dash_%02d_%02d"), Road + 1, Dash + 1), FVector(X, -6600.0f + Dash * 500.0f, 33.0f), FVector(0.12f, 1.4f, 0.03f), Yellow, false);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            const float Offset = Side * 270.0f;
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfill_NS_Sidewalk_%02d_%d"), Road + 1, Side), FVector(X + Offset, -2000.0f, 34.0f), FVector(1.0f, 106.0f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfill_NS_Curb_%02d_%d"), Road + 1, Side), FVector(X + Side * 205.0f, -2000.0f, 39.0f), FVector(0.12f, 106.0f, 0.18f), White, false);
        }
    }
    for (int32 Row = 0; Row < UE_ARRAY_COUNT(EastInfillYs); ++Row)
    {
        const float Y = EastInfillYs[Row];
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfill_EW_Road_%02d"), Row + 1), FVector(10050.0f, Y, 28.0f), FVector(33.0f, 4.2f, 0.08f), Asphalt);
        for (int32 Dash = 0; Dash < 5; ++Dash)
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfill_EW_Dash_%02d_%02d"), Row + 1, Dash + 1), FVector(8550.0f + Dash * 700.0f, Y, 33.0f), FVector(1.5f, 0.12f, 0.03f), Yellow, false);
        for (int32 Side = -1; Side <= 1; Side += 2)
        {
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfill_EW_Sidewalk_%02d_%d"), Row + 1, Side), FVector(10050.0f, Y + Side * 270.0f, 34.0f), FVector(33.0f, 1.0f, 0.14f), Concrete, false);
            AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfill_EW_Curb_%02d_%d"), Row + 1, Side), FVector(10050.0f, Y + Side * 205.0f, 39.0f), FVector(33.0f, 0.12f, 0.18f), White, false);
        }
        // Shared junction markings are generated once by the final connected-east grid above.
    }
    for (int32 Lamp = 0; Lamp < 8; ++Lamp)
    {
        const int32 RoadIndex = Lamp / 4, Corner = Lamp % 4;
        const float X = EastInfillXs[RoadIndex] + ((Corner % 2) == 0 ? -1.0f : 1.0f) * 330.0f;
        const float Y = EastInfillYs[(Corner / 2) * 2 + 1];
        AddPrimitive(CylinderMesh, *FString::Printf(TEXT("EastInfillLampPost_%02d"), Lamp + 1), FVector(X, Y, 250.0f), FVector(0.14f, 0.14f, 4.8f), FLinearColor(0.24f, 0.27f, 0.28f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfillLampArm_%02d"), Lamp + 1), FVector(X + 56.0f, Y, 485.0f), FVector(1.0f, 0.16f, 0.12f), FLinearColor(0.24f, 0.27f, 0.28f), false);
        AddPrimitive(SphereMesh, *FString::Printf(TEXT("EastInfillLampHead_%02d"), Lamp + 1), FVector(X + 102.0f, Y, 478.0f), FVector(0.40f, 0.46f, 0.16f), FLinearColor(0.91f, 0.80f, 0.54f), false);
        AddPrimitive(CubeMesh, *FString::Printf(TEXT("EastInfillLampDiffuser_%02d"), Lamp + 1), FVector(X + 102.0f, Y, 468.0f), FVector(0.30f, 0.34f, 0.04f), FLinearColor(1.0f, 0.92f, 0.72f), false);
        AddNightLight(*FString::Printf(TEXT("EastInfillNightLight_%02d"), Lamp + 1), FVector(X * 3.2f, Y * 5.0f, 450.0f), 3600.0f, 900.0f);
        AddNightLight(*FString::Printf(TEXT("EastInfillPedestrianLight_%02d"), Lamp + 1), FVector(X * 3.2f, Y * 5.0f, 125.0f), 1200.0f, 420.0f);
    }

    struct FEastBuilding { float X; float Y; float Height; FLinearColor Wall; FLinearColor Accent; };
    const FEastBuilding EastBuildings[] = {
        {6250.0f,-7000.0f,470.0f,FLinearColor(0.70f,0.63f,0.51f),FLinearColor(0.80f,0.48f,0.25f)},
        {7700.0f,-7000.0f,530.0f,FLinearColor(0.56f,0.65f,0.65f),FLinearColor(0.25f,0.52f,0.58f)},
        {6250.0f,-3900.0f,510.0f,FLinearColor(0.73f,0.69f,0.59f),FLinearColor(0.68f,0.34f,0.27f)},
        {7700.0f,-3900.0f,430.0f,FLinearColor(0.60f,0.65f,0.57f),FLinearColor(0.34f,0.52f,0.34f)},
        {6250.0f,-200.0f,550.0f,FLinearColor(0.63f,0.64f,0.68f),FLinearColor(0.38f,0.46f,0.61f)},
        {7700.0f,-200.0f,480.0f,FLinearColor(0.76f,0.69f,0.57f),FLinearColor(0.78f,0.55f,0.25f)},
        {6250.0f,3300.0f,450.0f,FLinearColor(0.61f,0.68f,0.68f),FLinearColor(0.28f,0.50f,0.56f)},
        {7700.0f,3300.0f,520.0f,FLinearColor(0.73f,0.64f,0.55f),FLinearColor(0.68f,0.38f,0.29f)}
    };
    for (int32 I = 0; I < UE_ARRAY_COUNT(EastBuildings); ++I)
    {
        const FEastBuilding& B = EastBuildings[I]; const float W = 440.0f, D = 300.0f, H = B.Height * 3.4f, Front = B.Y - D * 0.5f;
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodBuilding_%02d"),I+1),FVector(B.X,B.Y,25.0f+H*0.5f),FVector(W/100.0f,D/100.0f,H/100.0f),B.Wall);
        for (int32 InteriorFloor=0; InteriorFloor<5; ++InteriorFloor)
            AddFurnishedRoom(5000 + I, InteriorFloor, FVector(B.X,B.Y,0.0f), 340.0f, 230.0f,
                25.0f + H * (InteriorFloor + 0.5f) / 5.0f, InteriorFloor==0, InteriorFloor>0, InteriorFloor<4 ? H/5.0f : 0.0f);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodRoof_%02d"),I+1),FVector(B.X,B.Y,25.0f+H+20.0f),FVector(W*1.08f/100.0f,D*1.08f/100.0f,0.38f),FLinearColor(0.23f,0.27f,0.29f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodTopCornice_%02d"),I+1),FVector(B.X,Front-7.0f,25.0f+H+46.0f),FVector((W+24.0f)/100.0f,0.12f,0.14f),FLinearColor(0.35f,0.40f,0.42f),false);
        for (int32 Floor=1;Floor<=4;++Floor) for (int32 Bay=0;Bay<3;++Bay)
        {
            const float X=B.X+(Bay-1)*125.0f,Z=25.0f+H*Floor/5.0f;
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodWindowFrame_%02d_%d_%d"),I+1,Floor,Bay+1),FVector(X,Front-5.0f,Z),FVector(0.82f,0.10f,0.92f),FLinearColor(0.28f,0.34f,0.37f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodWindowGlass_%02d_%d_%d"),I+1,Floor,Bay+1),FVector(X,Front-11.0f,Z),FVector(0.62f,0.04f,0.70f),FLinearColor(0.60f,0.75f,0.77f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodWindowSill_%02d_%d_%d"),I+1,Floor,Bay+1),FVector(X,Front-14.0f,Z-49.0f),FVector(0.76f,0.16f,0.08f),FLinearColor(0.72f,0.65f,0.53f),false);
        }
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodCanopy_%02d"),I+1),FVector(B.X,Front-20.0f,245.0f),FVector(W*0.88f/100.0f,0.34f,0.26f),B.Accent,false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodSign_%02d"),I+1),FVector(B.X,Front-7.0f,284.0f),FVector(W*0.72f/100.0f,0.08f,0.30f),FLinearColor(0.91f,0.85f,0.70f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodDoorFrame_%02d"),I+1),FVector(B.X,Front-16.0f,100.0f),FVector(0.70f,0.05f,1.90f),FLinearColor(0.22f,0.28f,0.29f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodDoorLeaf_%02d"),I+1),FVector(B.X,Front-20.0f,96.0f),FVector(0.54f,0.03f,1.74f),FLinearColor(0.47f,0.35f,0.27f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodDoorGlass_%02d"),I+1),FVector(B.X,Front-22.0f,137.0f),FVector(0.40f,0.02f,0.68f),FLinearColor(0.59f,0.73f,0.74f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodSolar_%02d"),I+1),FVector(B.X,B.Y,25.0f+H+42.0f),FVector(1.0f,1.8f,0.05f),FLinearColor(0.17f,0.28f,0.34f),false);
    }
    for (int32 I=0;I<6;++I)
    {
        const float X=6000.0f+(I%2)*2600.0f,Y=-6500.0f+(I/2)*4700.0f;
        AddPrimitive(CylinderMesh,*FString::Printf(TEXT("EastNeighborhoodTreeTrunk_%02d"),I+1),FVector(X,Y,70.0f),FVector(0.22f,0.22f,1.4f),Trunk,false);
        AddPrimitive(SphereMesh,*FString::Printf(TEXT("EastNeighborhoodTreeCrown_%02d"),I+1),FVector(X,Y,195.0f),FVector(1.25f,1.25f,1.5f),Green,false);
        const float BenchX=X+120.0f, BenchY=Y-80.0f;
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodBench_%02d"),I+1),FVector(BenchX,BenchY,30.0f),FVector(1.35f,0.34f,0.12f),FLinearColor(0.29f,0.20f,0.13f),false);
        const float BenchLegOffsets[]={-52.0f,52.0f};
        for(int32 Leg=0;Leg<UE_ARRAY_COUNT(BenchLegOffsets);++Leg)
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodBenchLeg_%02d_%d"),I+1,Leg+1),FVector(BenchX+BenchLegOffsets[Leg],BenchY,18.0f),FVector(0.10f,0.28f,0.36f),FLinearColor(0.22f,0.26f,0.28f),false);
        const float SeatSlats[]={-15.0f,-5.0f,5.0f,15.0f};
        for(int32 Slat=0;Slat<UE_ARRAY_COUNT(SeatSlats);++Slat)
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodBenchSlat_%02d_%d"),I+1,Slat+1),FVector(BenchX,BenchY+SeatSlats[Slat],43.0f),FVector(1.26f,0.03f,0.03f),FLinearColor(0.64f,0.50f,0.34f),false);
        for (int32 Bolt = -1; Bolt <= 1; Bolt += 2)
            AddPrimitive(SphereMesh,*FString::Printf(TEXT("EastNeighborhoodBenchSeatBolt_%02d_%d"),I+1,Bolt),FVector(BenchX+Bolt*52.0f,BenchY-2.0f,45.0f),FVector(0.03f,0.03f,0.02f),FLinearColor(0.82f,0.72f,0.47f),false);
        AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodBenchBackrest_%02d"),I+1),FVector(BenchX,BenchY+22.0f,87.0f),FVector(1.28f,0.08f,0.48f),FLinearColor(0.38f,0.27f,0.18f),false);
        const float ArmOffsets[]={-65.0f,65.0f};
        for(int32 Arm=0;Arm<UE_ARRAY_COUNT(ArmOffsets);++Arm)
        {
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodBenchArmSupport_%02d_%d"),I+1,Arm+1),FVector(BenchX+ArmOffsets[Arm],BenchY,62.0f),FVector(0.09f,0.32f,0.09f),FLinearColor(0.22f,0.26f,0.28f),false);
            AddPrimitive(CubeMesh,*FString::Printf(TEXT("EastNeighborhoodBenchArmrest_%02d_%d"),I+1,Arm+1),FVector(BenchX+ArmOffsets[Arm],BenchY,69.0f),FVector(0.25f,0.36f,0.05f),FLinearColor(0.50f,0.38f,0.27f),false);
        }
    }

    // Pier marker posts at the edge of the water.
    for (int32 Index = 0; Index < 5; ++Index)
    {
        const float X = 1180.0f + Index * 115.0f;
        AddPrimitive(CylinderMesh, *FString::Printf(TEXT("PierPost_%02d"), Index + 1),
            FVector(X, 900.0f, 70.0f), FVector(0.22f, 0.22f, 1.4f), Trunk);
    }
}
