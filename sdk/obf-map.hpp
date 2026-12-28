#ifndef OBF_MAP_HPP
#define OBF_MAP_HPP

#include <cstring>

struct sdk_obf_alias {
	const char* plain;
	const char* obf;
};

static const sdk_obf_alias g_sdk_obf_aliases[] = {
	{ "TimeModel", "nua" },
	{ "BoolData", "jjt" },
	{ "IntData", "jjf" },
	{ "LongData", "jjj" },
	{ "BattleEntitiesModel", "zxl" },
	{ "BattleAimTargetUpdater", "kuc" },
	{ "BattleEntitiesUpdater", "zxq" },
	{ "BattleModel", "zdd" },
	{ "BattleScreenContent", "zdv" },
	{ "BattleUpdater", "zet" },
	{ "BlindedEffectViewDescriptions", "pvb" },
	{ "CopEquipDialogModel", "uuz" },
	{ "GrenadeViewDescriptions", "uda" },
	{ "WeaponInertiaData", "hno" },
	{ "PlayerMovementInputModel", "aqi" },
	{ "InventoryDialogModel", "zaj" },
	{ "InventoryModels", "lqz" },
	{ "InventoryRevealViewDescriptions", "obs" },
	{ "VoiceChatBattleRoomModel", "zrc" },
	{ "Game", "ago" },
	{ "GameModel", "agk" },
	{ "CustomizerViewDescription", "fuw" },
	{ "BattleCharacterCommonData", "bbh" },
	{ "BattleCharacterData", "bbp" },
	{ "BattleCharacterPrivateData", "bbw" },
	{ "BattleCharacterSlotData", "bbf" },
	{ "BattleEntityIdData", "bbm" },
	{ "BuyerData", "bvr" },
	{ "CargoData", "bvn" },
	{ "CashAmountData", "bvj" },
	{ "CustomizationData", "baw" },
	{ "HitData", "bzi" },
	{ "PlotData", "blh" },
	{ "PublicIdData", "brx" },
	{ "MainBuildingData", "bhc" },
	{ "MoneyWorkbenchData", "buq" },
	{ "TimestampData", "bob" },
	{ "BattleCharacterModel", "ilb" },
	{ "BattleCharacterPrivateModel", "izf" },
	{ "BattleCharacterSlotModel", "izw" },
	{ "BattleCharacterSlotsModel", "ixy" },
	{ "BuildingModel", "ibd" },
	{ "BuildingRandomCargoModel", "ibg" },
	{ "BuildingStaticCargoModel", "iim" },
	{ "BuyerModel", "iiw" },
	{ "CameraModel", "iit" },
	{ "CargoInventorySlotModel", "iel" },
	{ "CashLootNodeModel", "idf" },
	{ "CharacterHideObjectStateModel", "idv" },
	{ "CollectionTableRewardModel", "igv" },
	{ "ComputedReferences", "emt" },
	{ "DefenseBlockPublicModel", "yqx" },
	{ "DoorStateModel", "yma" },
	{ "HideObjectModel", "ych" },
	{ "InteractPositionModel", "ywl" },
	{ "DynamicLinesCountInventoryModel", "ytm" },
	{ "LootNodeStepsModel", "yhg" },
	{ "OutbuildingModel", "yun" },
	{ "PhysicsSceneModel", "yof" },
	{ "PlotModel", "yrs" },
	{ "PlotContainerModel", "yru" },
	{ "References", "emf" },
	{ "SettlementModel", "yir" },
	{ "ShelvingModel", "yib" },
	{ "StorageBoxModel", "yyg" },
	{ "VehicleEngineModel", "yxs" },
	{ "VelocityModel", "ysw" },
	{ "WorldEntitiesModel", "eqj" },
	{ "PhysicsData", "epy" },
	{ "AchievementComputedConfig", "eaj" },
	{ "PlayerRoleDescription", "evl" },
	{ "BattleCharacterSlotDescription", "gfi" },
	{ "LocationBuyerDescription", "exr" },
	{ "LocationCameraDescription", "exb" },
	{ "CargoDescription", "dms" },
	{ "LocationCashLootNodeDescription", "dwv" },
	{ "BattleCharacterConfig", "dnp" },
	{ "CharacterSexDescription", "dty" },
	{ "CopPresetDescription", "dav" },
	{ "LocationDefenseBlockDescription", "dbg" },
	{ "DoorStateDescription", "dyz" },
	{ "GrenadeDescription", "ddk" },
	{ "LocationHideObjectDescription", "dxl" },
	{ "AmmoDescription", "xmq" },
	{ "InventoryCellsSizeDescription", "xqh" },
	{ "InventoryItemDescription", "xqf" },
	{ "InventorySlotDescription", "dsx" },
	{ "KnockoutPhaseDescription", "xma" },
	{ "LootNodeLootDescription", "xcu" },
	{ "LootObjectItemDescription", "xwq" },
	{ "PlotDescription", "xho" },
	{ "WeaponBaseDescription", "xgx" },
	{ "WeaponComputedConfig", "xge" },
	{ "WeaponSkinDescription", "xgu" },
	{ "UnityEntry", "vtt" },
	{ "ClickButtonView", "pod" },
	{ "CompositeButtonView", "poa" },
	{ "BattleCameraModel", "kjt" },
	{ "BattleCharacterEntityModel", "hvz" },
	{ "BattleCharacterEntityView", "hzm" },
	{ "BattleCharacterStateModel", "izn" },
	{ "BattleCharacterSkeletonDeformationConfig", "dnt" },
	{ "BattleInputModel", "ezt" },
	{ "BattleStanceModel", "iat" },
	{ "AimTargetModel", "zgf" },
	{ "AimingModel", "irg" },
	{ "ArmedModel", "ilk" },
	{ "EventModel", "yji" },
	{ "FloatData", "jjm" },
	{ "PlayerRotationInputModel", "nuz" },
	{ "PrimitiveData`1", "jjr`1" },
	{ "WeaponAimCameraDescription", "xgs" },
	{ "WeaponAimCameraDescriptions", "gxe" },
	{ "WeaponModel", "ysv" },
	{ "WeaponSpreadArgsModel", "ysd" },
	{ "VehicleEntityView", "nea" },
	{ "VehicleSeatsModel", "igw" },
	{ "PlayerEntityModel", "nub" },
	{ "PlayerClientModel", "nui" },
	{ "BattleCharacterClientModel", "hva" },
	{ "SpriteRecoilModelUpdater", "kci" },
	{ "RecoilModel", "kce" },
	{ "BattleCameraModelUpdater", "kjw" },
	{ "CompositeUpdater", "vri" },
	{ "OpticsWeaponInertiaUpdater", "ntr" },
	{ "CharacterTransformModel", "ydi" },
	{ "TurningModel", "yxl" },
	{ "PrimitiveModel`1", "jjh`1" },
	{ "BVHTreeData", "emo" },
	{ "PhysicsStaticShapesData", "erv" },
	{ "PhysicsShapesData", "ekr" },
	{ "PhysicsRegularGridData", "epp" },
	{ "PhysicsLinkedListData`1", "ejc`1" },
	{ "PhysicsLinkedListLinksData", "ejf" },
	{ "PhysicsShapeLinkedListData`1", "ekz`1" },
	{ "LootNodeModel", "yhd" },
	{ "ContainerModel", "igd" },
	{ "StaticLootObjectModel", "ynm" },
	{ "WeaponDescription", "xga" },
	{ "CarModel", "iii" },
	{ "HelicopterModel", "ycq" },
	{ "ReplicationUtil", "gjn" },
};

inline int rr_obf_match(const char* runtime_name, const char* plain_short) {
	if (!runtime_name || !plain_short)
		return 0;

	if (!strcmp(runtime_name, plain_short))
		return 1;

	for (size_t i = 0; i < sizeof(g_sdk_obf_aliases) / sizeof(g_sdk_obf_aliases[0]); ++i) {
		if (!strcmp(g_sdk_obf_aliases[i].plain, plain_short) && !strcmp(runtime_name, g_sdk_obf_aliases[i].obf))
			return 1;
	}

	return 0;
}

inline const char* rr_obf_runtime_name(const char* plain_short) {
	if (!plain_short)
		return nullptr;

	for (size_t i = 0; i < sizeof(g_sdk_obf_aliases) / sizeof(g_sdk_obf_aliases[0]); ++i) {
		if (!strcmp(g_sdk_obf_aliases[i].plain, plain_short))
			return g_sdk_obf_aliases[i].obf;
	}

	return nullptr;
}

#endif
