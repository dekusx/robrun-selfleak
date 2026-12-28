#ifndef TYPEINFO_HPP
#define TYPEINFO_HPP

#define RR_TYPEINFO_PE_TIMESTAMP  0x6B2E7582u
#define RR_TYPEINFO_PE_IMAGE_SIZE 0x099AB000u

struct sdk_typeinfo {
	const char* name;
	const char* ns;
	unsigned rva;
};

static const sdk_typeinfo g_sdk_typeinfo_table[] = {
	{ "GameModel", "Game", 0x8B4B698u },
	{ "GameModels", "Models.Models", 0x8AD0C78u },
	{ "References", "Models.Models", 0x8ACFD30u },
	{ "ComputedReferences", "Models.Models", 0x8AD0850u },
	{ "BattleModel", "Game.Battle", 0x8AD3028u },
	{ "BattleEntitiesModel", "Game.Battle", 0x8AE2D40u },
	{ "BattleEntitiesUpdater", "Game.Battle", 0x8AE3008u },
	{ "BattleUpdater", "Game.Battle", 0x8AD3F78u },
	{ "WorldEntitiesModel", "Models.Models.WorldEntities", 0x8AD51F8u },
	{ "BattleCameraModel", "Game.Battle.Entities.Player.Camera", 0x8B82F68u },
	{ "CinemachineBrain", "Unity.Cinemachine", 0x8B37D98u },
	{ "BattleCharacterModel", "Models.Models.BattleCharacter", 0x8B488B0u },
	{ "PlayerMovementInputModel", "Game.Battle.EntityModel.Player", 0x8B55140u },
	{ "LookDirectionModel", "Models.Models.LookDirection", 0x8AAEF40u },
	{ "LookDirectionInputModel", "Models.Models.LookDirectionInput", 0x8AB0580u },
	{ "InventoryItemDescription", "Models.References.Inventory", 0x8B88728u },
	{ "InventoryItemDescriptions", "Models.ReferencesProject.Descriptions.Inventory", 0x8B1DB88u },
	{ "InventoryItemSellPriceModifier", "Models.References.Inventory", 0x8B88CB8u },
	{ "WeaponDescription", "Models.References.Weapon", 0x8B7F3C0u },
	{ "AmmoDescription", "Models.References.Inventory", 0x8B84FD8u },
	{ "ContainerModel", "Models.Models.Container", 0x8B420F0u },
	{ "LootModel", "Models.Models.LootModel", 0x8AB0840u },
	{ "LootNodeModel", "Models.Models.LootNode", 0x8AAF0A0u },
	{ "LootNodeDescription", "Models.References.LootNode", 0x8B7BB80u },
	{ "LocationLootNodeDescription", "Models.References.LootNode", 0x8B7BFB8u },
	{ "LootObjectItemDescription", "Models.References.LootObject", 0x8B8FD58u },
	{ "StaticLootObjectModel", "Models.Models.LootObjectModel.Static", 0x8ABA558u },
	{ "RandomLootObjectModel", "Models.Models.LootObjectModel.Random", 0x8ABA980u },
	{ "HideObjectModel", "Models.Models.HideObject", 0x8AA6018u },
	{ "HideObjectDescription", "Models.References.HideObject", 0x8ABF7D8u },
	{ "LocationHideObjectDescription", "Models.References.HideObject", 0x8AC0190u },
	{ "CameraModel", "Models.Models.Camera", 0x8B46018u },
	{ "LocationCameraDescription", "Models.References.Camera", 0x8ADB8E0u },
	{ "LocationContainerDescription", "Models.References.Container", 0x8AC30D8u },
	{ "CarModel", "Models.Models.Car", 0x8B450B8u },
	{ "CarEntityModel", "Game.Battle.EntityModel.Car", 0x8B224D8u },
	{ "HelicopterModel", "Models.Models.Helicopter", 0x8AA69D8u },
	{ "HelicopterEntityModel", "Game.Battle.EntityModel.Helicopter.Models", 0x8ACCBA0u },
	{ "InVehicleModel", "Models.Models.InVehicle", 0x8AA5BF0u },
	{ "VehicleSeatSlotDescription", "Models.References.Vehicle.Seat", 0x8B910D0u },
	{ "BuildingModel", "Models.Models.BuildingModel", 0x8B391C0u },
	{ "PlotModel", "Models.Models.Plot", 0x8AC1338u },
	{ "PlotData", "Models.Data", 0x8B6D3F0u },
	{ "SettlementModel", "Models.Models.Settlement", 0x8AB1788u },
	{ "Game", "Game", 0x8B4B968u },
	{ "BattleCharacterEntityModel", "Game.Battle.EntityModel.BattleCharacter", 0x8B33CF0u },
	{ "BattleCharacterConfig", "Models.References.Character", 0x8AB4310u },
	{ "BattleCharacterStateModel", "Models.Models.BattleCharacter", 0x8B5F910u },
	{ "BattleInputModel", "Models.Prediction.BattleInput", 0x8ADCF20u },
	{ "BattleAimTargetUpdater", "Game.Battle.Entities.Player.Camera", 0x8B8B330u },
	{ "AimTargetModel", "Models.Models.AimTarget", 0x8AD5450u },
	{ "AimingModel", "Models.Models.Aiming", 0x8B52E98u },
	{ "EventModel", "Models.Models.Event", 0x8AB2B00u },
	{ "WeaponAimCameraDescriptions", "Models.References.Weapon", 0x8B18B08u },
	{ "WeaponAimCameraDescription", "Models.References.Weapon", 0x8B80608u },
	{ "WeaponSpreadArgsModel", "Models.Models.WeaponSpreadArgs", 0x8AC2120u },
	{ "BoolData", "Models.Data", 0x8B69AC8u },
	{ "IntData", "Models.Data", 0x8B69690u },
	{ "LongData", "Models.Data", 0x8B697F8u },
	{ "FloatData", "Models.Data", 0x8B69960u },
	{ "PlayerEntityModel", "Game.Battle.EntityModel.Player", 0x8AD0A30u },
	{ "PlayerClientModel", "Game.Battle.EntityModel.Player", 0x8AD0FC0u },
	{ "SpriteRecoilModelUpdater", "Game.Battle.Entities.Player.Recoil", 0x8B7AA28u },
	{ "RecoilModel", "Game.Battle.Entities.Player.Recoil", 0x8B7A488u },
	{ "CompositeUpdater", "Core.Updater", 0x8B5A0F0u },
	{ "CharacterTransformModel", "Models.Models.TransformModel", 0x8AA8008u },
	{ "ReplicationUtil", "Models.Replication", 0x8B02AE8u },
};

#define RR_TYPEINFO_COUNT (sizeof(g_sdk_typeinfo_table) / sizeof(g_sdk_typeinfo_table[0]))

#endif
