// Diff mirrored ID tables in jbwapi_unit_commands.h against vendored BWAPI 4.4
// Enum headers. Offline / no SCR.
#include "jbwapi_unit_commands.h"
#include <BWAPI/Order.h>
#include <BWAPI/TechType.h>
#include <BWAPI/UnitCommandType.h>
#include <BWAPI/UnitType.h>
#include <BWAPI/UpgradeType.h>
#include <cstdio>

namespace {
int failures = 0;
void expect(bool ok, const char* name) {
  if (!ok) {
    std::printf("FAIL %s\n", name);
    ++failures;
  } else {
    std::printf("OK %s\n", name);
  }
}
void expect_eq(int got, int want, const char* name) {
  if (got != want) {
    std::printf("FAIL %s: got %d want %d\n", name, got, want);
    ++failures;
  } else {
    std::printf("OK %s=%d\n", name, want);
  }
}
}  // namespace

int main() {
  using namespace jbwapi_cmds;
  namespace UTE = BWAPI::UnitTypes::Enum;
  namespace TE = BWAPI::TechTypes::Enum;
  namespace OE = BWAPI::Orders::Enum;
  namespace UCE = BWAPI::UnitCommandTypes::Enum;
  namespace UGE = BWAPI::UpgradeTypes::Enum;

  // ---- UnitCommandTypes (full contiguous mirror) ----
  expect_eq(UCT::Attack_Move, UCE::Attack_Move, "UCT::Attack_Move");
  expect_eq(UCT::Attack_Unit, UCE::Attack_Unit, "UCT::Attack_Unit");
  expect_eq(UCT::Build, UCE::Build, "UCT::Build");
  expect_eq(UCT::Build_Addon, UCE::Build_Addon, "UCT::Build_Addon");
  expect_eq(UCT::Train, UCE::Train, "UCT::Train");
  expect_eq(UCT::Morph, UCE::Morph, "UCT::Morph");
  expect_eq(UCT::Research, UCE::Research, "UCT::Research");
  expect_eq(UCT::Upgrade, UCE::Upgrade, "UCT::Upgrade");
  expect_eq(UCT::Set_Rally_Position, UCE::Set_Rally_Position, "UCT::Set_Rally_Position");
  expect_eq(UCT::Set_Rally_Unit, UCE::Set_Rally_Unit, "UCT::Set_Rally_Unit");
  expect_eq(UCT::Move, UCE::Move, "UCT::Move");
  expect_eq(UCT::Patrol, UCE::Patrol, "UCT::Patrol");
  expect_eq(UCT::Hold_Position, UCE::Hold_Position, "UCT::Hold_Position");
  expect_eq(UCT::Stop, UCE::Stop, "UCT::Stop");
  expect_eq(UCT::Follow, UCE::Follow, "UCT::Follow");
  expect_eq(UCT::Gather, UCE::Gather, "UCT::Gather");
  expect_eq(UCT::Return_Cargo, UCE::Return_Cargo, "UCT::Return_Cargo");
  expect_eq(UCT::Repair, UCE::Repair, "UCT::Repair");
  expect_eq(UCT::Burrow, UCE::Burrow, "UCT::Burrow");
  expect_eq(UCT::Unburrow, UCE::Unburrow, "UCT::Unburrow");
  expect_eq(UCT::Cloak, UCE::Cloak, "UCT::Cloak");
  expect_eq(UCT::Decloak, UCE::Decloak, "UCT::Decloak");
  expect_eq(UCT::Siege, UCE::Siege, "UCT::Siege");
  expect_eq(UCT::Unsiege, UCE::Unsiege, "UCT::Unsiege");
  expect_eq(UCT::Lift, UCE::Lift, "UCT::Lift");
  expect_eq(UCT::Land, UCE::Land, "UCT::Land");
  expect_eq(UCT::Load, UCE::Load, "UCT::Load");
  expect_eq(UCT::Unload, UCE::Unload, "UCT::Unload");
  expect_eq(UCT::Unload_All, UCE::Unload_All, "UCT::Unload_All");
  expect_eq(UCT::Unload_All_Position, UCE::Unload_All_Position, "UCT::Unload_All_Position");
  expect_eq(UCT::Right_Click_Position, UCE::Right_Click_Position, "UCT::Right_Click_Position");
  expect_eq(UCT::Right_Click_Unit, UCE::Right_Click_Unit, "UCT::Right_Click_Unit");
  expect_eq(UCT::Halt_Construction, UCE::Halt_Construction, "UCT::Halt_Construction");
  expect_eq(UCT::Cancel_Construction, UCE::Cancel_Construction, "UCT::Cancel_Construction");
  expect_eq(UCT::Cancel_Addon, UCE::Cancel_Addon, "UCT::Cancel_Addon");
  expect_eq(UCT::Cancel_Train, UCE::Cancel_Train, "UCT::Cancel_Train");
  expect_eq(UCT::Cancel_Train_Slot, UCE::Cancel_Train_Slot, "UCT::Cancel_Train_Slot");
  expect_eq(UCT::Cancel_Morph, UCE::Cancel_Morph, "UCT::Cancel_Morph");
  expect_eq(UCT::Cancel_Research, UCE::Cancel_Research, "UCT::Cancel_Research");
  expect_eq(UCT::Cancel_Upgrade, UCE::Cancel_Upgrade, "UCT::Cancel_Upgrade");
  expect_eq(UCT::Use_Tech, UCE::Use_Tech, "UCT::Use_Tech");
  expect_eq(UCT::Use_Tech_Position, UCE::Use_Tech_Position, "UCT::Use_Tech_Position");
  expect_eq(UCT::Use_Tech_Unit, UCE::Use_Tech_Unit, "UCT::Use_Tech_Unit");
  expect_eq(UCT::Place_COP, UCE::Place_COP, "UCT::Place_COP");
  expect_eq(UCT::None, UCE::None, "UCT::None");
  expect_eq(UCT::Unknown, UCE::Unknown, "UCT::Unknown");

  // ---- UnitTypes special-case mirror (regressions: Carrier 71→72 already landed) ----
  expect_eq(UT::Terran_Marine, UTE::Terran_Marine, "UT::Terran_Marine");
  expect_eq(UT::Terran_Vulture, UTE::Terran_Vulture, "UT::Terran_Vulture");
  expect_eq(UT::Terran_SCV, UTE::Terran_SCV, "UT::Terran_SCV");
  expect_eq(UT::Terran_Dropship, UTE::Terran_Dropship, "UT::Terran_Dropship");
  expect_eq(UT::Zerg_Larva, UTE::Zerg_Larva, "UT::Zerg_Larva");
  expect_eq(UT::Zerg_Zergling, UTE::Zerg_Zergling, "UT::Zerg_Zergling");
  expect_eq(UT::Zerg_Hydralisk, UTE::Zerg_Hydralisk, "UT::Zerg_Hydralisk");
  expect_eq(UT::Zerg_Overlord, UTE::Zerg_Overlord, "UT::Zerg_Overlord");
  expect_eq(UT::Zerg_Mutalisk, UTE::Zerg_Mutalisk, "UT::Zerg_Mutalisk");
  expect_eq(UT::Zerg_Infested_Terran, UTE::Zerg_Infested_Terran, "UT::Zerg_Infested_Terran");
  expect(UTE::Zerg_Broodling == 40, "Broodling is 40 (not Infested Terran)");
  expect_eq(UT::Hero_Yggdrasill, UTE::Hero_Yggdrasill, "UT::Hero_Yggdrasill");
  expect_eq(UT::Protoss_Probe, UTE::Protoss_Probe, "UT::Protoss_Probe");
  expect_eq(UT::Protoss_Shuttle, UTE::Protoss_Shuttle, "UT::Protoss_Shuttle");
  expect(UTE::Protoss_Arbiter == 71, "Arbiter is 71");
  expect_eq(UT::Protoss_Carrier, UTE::Protoss_Carrier, "UT::Protoss_Carrier");
  expect_eq(UT::Protoss_Interceptor, UTE::Protoss_Interceptor, "UT::Protoss_Interceptor");
  expect_eq(UT::Hero_Warbringer, UTE::Hero_Warbringer, "UT::Hero_Warbringer");
  expect_eq(UT::Hero_Gantrithor, UTE::Hero_Gantrithor, "UT::Hero_Gantrithor");
  expect_eq(UT::Protoss_Reaver, UTE::Protoss_Reaver, "UT::Protoss_Reaver");
  expect_eq(UT::Protoss_Scarab, UTE::Protoss_Scarab, "UT::Protoss_Scarab");
  expect_eq(UT::Terran_Comsat_Station, UTE::Terran_Comsat_Station, "UT::Terran_Comsat_Station");
  expect_eq(UT::Terran_Nuclear_Silo, UTE::Terran_Nuclear_Silo, "UT::Terran_Nuclear_Silo");
  expect_eq(UT::Terran_Refinery, UTE::Terran_Refinery, "UT::Terran_Refinery");
  expect_eq(UT::Terran_Control_Tower, UTE::Terran_Control_Tower, "UT::Terran_Control_Tower");
  expect_eq(UT::Terran_Covert_Ops, UTE::Terran_Covert_Ops, "UT::Terran_Covert_Ops");
  expect_eq(UT::Terran_Physics_Lab, UTE::Terran_Physics_Lab, "UT::Terran_Physics_Lab");
  expect_eq(UT::Terran_Machine_Shop, UTE::Terran_Machine_Shop, "UT::Terran_Machine_Shop");
  expect_eq(UT::Terran_Reactor, UTE::Unused_Terran2, "UT::Terran_Reactor==Unused_Terran2");
  expect_eq(UT::Terran_Bunker, UTE::Terran_Bunker, "UT::Terran_Bunker");
  expect_eq(UT::Zerg_Hatchery, UTE::Zerg_Hatchery, "UT::Zerg_Hatchery");
  expect_eq(UT::Zerg_Lair, UTE::Zerg_Lair, "UT::Zerg_Lair");
  expect_eq(UT::Zerg_Nydus_Canal, UTE::Zerg_Nydus_Canal, "UT::Zerg_Nydus_Canal");
  expect(UTE::Zerg_Defiler_Mound == 136, "Defiler_Mound is 136 (not Nydus)");
  expect_eq(UT::Zerg_Spire, UTE::Zerg_Spire, "UT::Zerg_Spire");
  expect_eq(UT::Zerg_Creep_Colony, UTE::Zerg_Creep_Colony, "UT::Zerg_Creep_Colony");
  expect_eq(UT::Zerg_Extractor, UTE::Zerg_Extractor, "UT::Zerg_Extractor");
  expect_eq(UT::Protoss_Assimilator, UTE::Protoss_Assimilator, "UT::Protoss_Assimilator");
  expect_eq(UT::None, UTE::None, "UT::None");

  // ---- Orders ----
  expect_eq(Ord::Stop, OE::Stop, "Ord::Stop");
  expect_eq(Ord::Guard, OE::Guard, "Ord::Guard");
  expect_eq(Ord::PlayerGuard, OE::PlayerGuard, "Ord::PlayerGuard");
  expect_eq(Ord::Move, OE::Move, "Ord::Move");
  expect_eq(Ord::Attack1, OE::Attack1, "Ord::Attack1");
  expect_eq(Ord::AttackUnit, OE::AttackUnit, "Ord::AttackUnit");
  expect_eq(Ord::AttackMove, OE::AttackMove, "Ord::AttackMove");
  expect_eq(Ord::TowerAttack, OE::TowerAttack, "Ord::TowerAttack");
  expect_eq(Ord::DroneStartBuild, OE::DroneStartBuild, "Ord::DroneStartBuild");
  expect_eq(Ord::CastInfestation, OE::CastInfestation, "Ord::CastInfestation");
  expect_eq(Ord::PlaceBuilding, OE::PlaceBuilding, "Ord::PlaceBuilding");
  expect_eq(Ord::PlaceProtossBuilding, OE::PlaceProtossBuilding, "Ord::PlaceProtossBuilding");
  expect_eq(Ord::Repair, OE::Repair, "Ord::Repair");
  expect_eq(Ord::PlaceAddon, OE::PlaceAddon, "Ord::PlaceAddon");
  expect_eq(Ord::RallyPointUnit, OE::RallyPointUnit, "Ord::RallyPointUnit");
  expect_eq(Ord::RallyPointTile, OE::RallyPointTile, "Ord::RallyPointTile");
  expect_eq(Ord::BuildNydusExit, OE::BuildNydusExit, "Ord::BuildNydusExit");
  expect_eq(Ord::Follow, OE::Follow, "Ord::Follow");
  expect_eq(Ord::CarrierAttack, OE::CarrierAttack, "Ord::CarrierAttack");
  expect_eq(Ord::ReaverAttack, OE::ReaverAttack, "Ord::ReaverAttack");
  expect_eq(Ord::BuildingLand, OE::BuildingLand, "Ord::BuildingLand");
  expect_eq(Ord::Harvest1, OE::Harvest1, "Ord::Harvest1");
  expect_eq(Ord::PickupTransport, OE::PickupTransport, "Ord::PickupTransport");
  expect_eq(Ord::PickupBunker, OE::PickupBunker, "Ord::PickupBunker");
  expect_eq(Ord::ArchonWarp, OE::ArchonWarp, "Ord::ArchonWarp");
  expect_eq(Ord::MoveUnload, OE::MoveUnload, "Ord::MoveUnload");
  expect_eq(Ord::FireYamatoGun, OE::FireYamatoGun, "Ord::FireYamatoGun");
  expect_eq(Ord::CastLockdown, OE::CastLockdown, "Ord::CastLockdown");
  expect_eq(Ord::PlaceMine, OE::PlaceMine, "Ord::PlaceMine");
  expect_eq(Ord::CastPsionicStorm, OE::CastPsionicStorm, "Ord::CastPsionicStorm");
  expect_eq(Ord::Patrol, OE::Patrol, "Ord::Patrol");
  expect_eq(Ord::CTFCOP2, OE::CTFCOP2, "Ord::CTFCOP2");
  expect_eq(Ord::MedicHeal, OE::MedicHeal, "Ord::MedicHeal");
  expect_eq(Ord::HealMove, OE::HealMove, "Ord::HealMove");
  expect_eq(Ord::DarkArchonMeld, OE::DarkArchonMeld, "Ord::DarkArchonMeld");
  expect_eq(Ord::None, OE::None, "Ord::None");

  // ---- TechTypes ----
  expect_eq(Tech::Stim_Packs, TE::Stim_Packs, "Tech::Stim_Packs");
  expect_eq(Tech::Lockdown, TE::Lockdown, "Tech::Lockdown");
  expect_eq(Tech::Spider_Mines, TE::Spider_Mines, "Tech::Spider_Mines");
  expect_eq(Tech::Tank_Siege_Mode, TE::Tank_Siege_Mode, "Tech::Tank_Siege_Mode");
  expect_eq(Tech::Yamato_Gun, TE::Yamato_Gun, "Tech::Yamato_Gun");
  expect_eq(Tech::Cloaking_Field, TE::Cloaking_Field, "Tech::Cloaking_Field");
  expect_eq(Tech::Personnel_Cloaking, TE::Personnel_Cloaking, "Tech::Personnel_Cloaking");
  expect_eq(Tech::Burrowing, TE::Burrowing, "Tech::Burrowing");
  expect(TE::Dark_Swarm == 14, "Dark_Swarm is 14 (not Archon_Warp)");
  expect(TE::Plague == 15, "Plague is 15 (not Dark_Archon_Meld)");
  expect_eq(Tech::Archon_Warp, TE::Archon_Warp, "Tech::Archon_Warp");
  expect_eq(Tech::Dark_Archon_Meld, TE::Dark_Archon_Meld, "Tech::Dark_Archon_Meld");
  expect_eq(Tech::Psionic_Storm, TE::Psionic_Storm, "Tech::Psionic_Storm");
  expect_eq(Tech::Healing, TE::Healing, "Tech::Healing");
  expect_eq(Tech::Nuclear_Strike, TE::Nuclear_Strike, "Tech::Nuclear_Strike");

  // ---- tech_order ↔ vendor TechType.cpp techOrders[] (header-only check) ----
  expect_eq(tech_order(Tech::Lockdown), Ord::CastLockdown, "tech_order Lockdown");
  expect_eq(tech_order(Tech::Spider_Mines), Ord::PlaceMine, "tech_order Spider_Mines");
  expect_eq(tech_order(Tech::Yamato_Gun), Ord::FireYamatoGun, "tech_order Yamato_Gun");
  expect_eq(tech_order(Tech::Psionic_Storm), Ord::CastPsionicStorm, "tech_order Psionic_Storm");
  expect_eq(tech_order(Tech::Healing), Ord::MedicHeal, "tech_order Healing→MedicHeal");
  expect_eq(tech_order(Tech::Scanner_Sweep), Ord::CastScannerSweep, "tech_order Scanner");
  expect_eq(tech_order(Tech::Nuclear_Strike), Ord::NukePaint, "tech_order Nuke");
  expect_eq(tech_order(Tech::Archon_Warp), Ord::None, "tech_order Archon_Warp is None");
  expect_eq(tech_order(Tech::Dark_Archon_Meld), Ord::None, "tech_order Dark_Archon_Meld is None");
  expect_eq(tech_order(Tech::Stim_Packs), Ord::None, "tech_order Stim is None");
  expect_eq(tech_order(Tech::Tank_Siege_Mode), Ord::None, "tech_order Siege Mode is None");
  expect_eq(tech_order(Tech::Burrowing), Ord::None, "tech_order Burrowing is None");

  // ---- Addon set ----
  expect(is_addon_type(UTE::Terran_Comsat_Station), "Comsat addon");
  expect(is_addon_type(UTE::Terran_Nuclear_Silo), "Silo addon");
  expect(is_addon_type(UTE::Terran_Control_Tower), "Control Tower addon");
  expect(is_addon_type(UTE::Terran_Covert_Ops), "Covert Ops addon");
  expect(is_addon_type(UTE::Terran_Physics_Lab), "Physics Lab addon");
  expect(is_addon_type(UTE::Terran_Machine_Shop), "Machine Shop addon");
  expect(is_addon_type(UTE::Unused_Terran2), "Reactor/Unused_Terran2 addon");
  expect(!is_addon_type(UTE::Terran_Starport), "Starport not addon");
  expect(!is_addon_type(UTE::Terran_Science_Facility), "Science Facility not addon");
  expect(!is_addon_type(UTE::Terran_Engineering_Bay), "Engineering Bay not addon");
  expect(!is_addon_type(UTE::Terran_Academy), "Academy not addon");

  // ---- Spot-check UpgradeTypes enum continuity (mirrored via Research/Upgrade extra) ----
  expect_eq(0, UGE::Terran_Infantry_Armor, "Upgrade Terran_Infantry_Armor");
  expect_eq(16, UGE::U_238_Shells, "Upgrade U_238_Shells");
  expect_eq(43, UGE::Carrier_Capacity, "Upgrade Carrier_Capacity");
  expect_eq(61, UGE::None, "Upgrade None");

  if (failures) {
    std::printf("%d failures\n", failures);
    return 1;
  }
  std::puts("bwapi44_id_tables_test PASS");
  return 0;
}
