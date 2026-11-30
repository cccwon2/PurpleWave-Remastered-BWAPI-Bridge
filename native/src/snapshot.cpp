#include "snapshot.h"
#include "snapshot_convert.h"
#include "snapshot_events.h"
#include "snapshot_map.h"
#include "scr_profile_13515_x86.h"
#include "scr_layout.h"
#include "isattackframe_diag.h"
#include "bullet_snapshot.h"
#include "bullets_diag.h"
#include "bullets_reader.h"
#include "worker_timing.h"
#include "session.h"
#include "team_view.h"
#include <BWAPI.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

using scr::read;
namespace G = layout::Game;
namespace U = layout::Unit;
namespace P = layout::Player;
namespace {
uint64_t identity(uint32_t p) { return (uint64_t(p) << 8) | read<uint8_t>(p + U::minor_unique_index); }
template<size_t N> void text(char (&dest)[N], uint32_t p, size_t length) {
  std::memcpy(dest, reinterpret_cast<const void*>(p), std::min(length,N-1)); dest[std::min(length,N-1)] = 0;
}
}
int Snapshot::id_for(uint32_t p) {
  auto key = identity(p); auto found = ids.find(key);
  if (found != ids.end()) return found->second;
  if (entries.size() == 10000) throw std::runtime_error("BWAPI unit identity limit reached");
  int id = static_cast<int>(entries.size());
  entries.push_back({p,read<uint8_t>(p + U::minor_unique_index)}); ids.emplace(key,id); return id;
}
int Snapshot::known_id(uint32_t p) const {
  if (!p) return -1;
  auto found=ids.find(identity(p)); return found == ids.end() ? -1 : found->second;
}
uint32_t Snapshot::raw_unit(int id) const {
  return id >= 0 && size_t(id)<entries.size() && entries[id].seen ? entries[id].pointer : 0;
}
uint32_t Snapshot::unit_handle(int id) const {
  // Command translation must resolve targets even when the unit was not re-seen
  // this frame (brief fog / list skip). raw_unit() requires seen=true and would
  // make Attack_Unit throw "expired unit handle", aborting the whole batch —
  // endgame stall when the last Refinery flickers out of the visible list.
  if (id < 0 || size_t(id) >= entries.size()) return 0;
  uint32_t p = entries[id].pointer;
  if (!p) return 0;
  auto start=scr::units(); auto length=read<uint32_t>(scr::addr(0x10436f4));
  const auto end=start+length*U::size;
  if (p<start || p>=end || (p-start)%U::size) return 0;
  return static_cast<uint32_t>((p-start)/U::size+1) | (uint32_t(read<uint8_t>(p+U::minor_unique_index)) << (length>1700 ? 13:11));
}
void Snapshot::event(BWAPI::EventType::Enum type,int v1,int v2) {
  if (data->eventCount >= data->MAX_EVENTS) throw std::runtime_error("BWAPI event capacity exceeded");
  auto& e=data->events[data->eventCount++]; e.type=type; e.v1=v1; e.v2=v2;
}
bool Snapshot::update(bool first) {
  const auto g=scr::game();
  if (!g || scr::is_replay()) return false;
  auto width=read<uint16_t>(g+G::map_width_tiles),height=read<uint16_t>(g+G::map_height_tiles);
  auto self=scr::local_player_id();
  if (!width || width>256 || !height || height>256 || self>=8) return false;
  data->eventCount=data->eventStringCount=0;
  data->self=self; data->neutral=11; data->enemy=-1;
  data->client_version=BWAPI::CLIENT_VERSION;
  // JBWAPI Game.init sets Game.self=null when isReplay is true, which NPEs
  // PurpleWave Players.get(game.self). This path already rejected SCR replays
  // above; clear the flag every frame so stale/torn shared-memory bytes cannot
  // leave the client in replay mode after MatchStart.
  data->isReplay=false;
  data->isInGame=true; data->isPaused=scr::is_paused()!=0;
  data->isMultiplayer=scr::is_multiplayer()!=0;
  data->isBattleNet=false;
  data->frameCount=read<uint32_t>(g+G::frame_count);
  data->elapsedTime=read<uint32_t>(g+G::elapsed_seconds);
  data->mapWidth=width; data->mapHeight=height;
  data->gameType=read<uint16_t>(scr::addr(0x1240e58)+40);
  data->fps=24; data->averageFPS=24.; data->hasGUI=true;
  // Commands use the game's turn queue. Timing has to be measured before enabling bots.
  data->latencyFrames=2; data->remainingLatencyFrames=2; data->latencyTime=84;
  data->remainingLatencyTime=84; data->hasLatCom=false;
  if(data->isMultiplayer) {
    const auto rate=read<uint32_t>(scr::addr(0x1240e58)+44);
    const auto user_delay=std::min(read<uint32_t>(scr::addr(0x1241288)),2u);
    // Native SCR's configured turn rate and user delay provide a latency
    // estimate. The command queue remains owned and paced by the game.
    data->latencyFrames=WorkerTiming::estimate_frames(rate,user_delay);
    data->latencyTime=WorkerTiming::estimate_ms(rate,user_delay);
    data->remainingLatencyFrames=data->latencyFrames;
    data->remainingLatencyTime=data->latencyTime;
  }
  data->screenX=scr::screen_x(); data->screenY=scr::screen_y();
  update_players(g);
  // JBWAPI Game.init indexes players[getEnemy()] without bounds checks. Leave a
  // participating opponent when alliances did not yet mark one as enemy.
  if (data->enemy < 0) {
    for (unsigned i = 0; i < 8; ++i) {
      if (i == unsigned(data->self)) continue;
      if (!data->players[i].isParticipating) continue;
      data->enemy = static_cast<int>(i);
      break;
    }
  }
  update_map(g,first);
  {
    std::array<uint8_t,8> types{};
    for(unsigned i=0;i<8;++i)types[i]=read<uint8_t>(scr::players()+i*P::size+P::player_type);
    ally_slots=team_view::allies_of(self,types,[g](unsigned i,unsigned j){return read<uint8_t>(g+G::alliances+i*12+j);});
  }
  for (auto& e:entries) { e.seen=false; e.alive=false; }
  std::vector<int> current;
  for (uint32_t head : {scr::first_active_unit(),scr::first_hidden_unit()}) {
    const bool hidden_list = (head == scr::first_hidden_unit());
    traversed.clear();
    for (uint32_t p=head;p;p=read<uint32_t>(p+4)) {
      if (traversed.size()>=10000 || !traversed.insert(p).second) throw std::runtime_error("Invalid SCR unit list");
      const auto sprite=read<uint32_t>(p+12);
      const auto type=read<uint16_t>(p+U::unit_id);
      const auto owner=read<uint8_t>(p+U::player);
      const auto order=read<uint8_t>(p+U::order);
      // BWAPI isUnitAlive: no sprite or Die ⇒ not alive for event purposes.
      if (!sprite || type>=228 || owner>=12) continue;
      if (order==BWAPI::Orders::Die) continue;
      if (hidden_list && (type==BWAPI::UnitTypes::Unknown || type==BWAPI::UnitTypes::Protoss_Scarab)) continue;
      int id=id_for(p);
      entries[id].alive=true;
      // Own hidden units (e.g. loaded passengers and larva) remain accessible.
      auto visibility=read<uint8_t>(sprite+layout::Sprite::visibility_mask);
      if (owner!=self && owner!=11 && !(visibility & (1u<<self))) continue;
      // BWAPI's client snapshots static neutral units on the first frame. Allied
      // units appear from the next frame (as neutral) so they are never taken
      // for map-blocking neutral buildings.
      if (first && ally_as_neutral && ally_slots[owner]) continue;
      entries[id].seen=true; current.push_back(id);
    }
  }
  auto emit=[&](BWAPI::EventType::Enum type,int v1,int v2){ event(type,v1,v2); };
  // JBWAPI EventHandler allocates Game.units on MatchStart — must be first.
  // BWAPI push_front(MatchStart) after unit collect yields the same client order.
  if (first) snapshot_events::emit_match_start(emit);
  // PlayerLeft rising edges (GameUpdate before unit callbacks).
  for (unsigned i=0;i<12;++i) {
    const bool now_left=data->players[i].leftGame;
    snapshot_events::emit_player_left(static_cast<int>(i),player_left_prev[i],now_left,emit);
    player_left_prev[i]=now_left;
  }
  for (int id:current) {
    update_unit(id);
    auto& e=entries[id]; auto& after=data->units[id];
    snapshot_events::UnitHistory hist{
        e.was_alive,e.accessible,e.was_visible,e.was_completed,
        e.last_type,e.last_player,e.nuke_detected};
    // Without CMI, accessible units are treated visible (BWAPI Show paired with Discover).
    const bool visible=true;
    snapshot_events::UnitFrameState st{id,true,true,visible,after.isCompleted!=0,after.type,after.player};
    snapshot_events::emit_accessible_primary(st,hist,emit);
    snapshot_events::emit_morph_renegade(st,hist,emit);
    // NukeDetect: Ghost NukeTrack (GameUnits::extractUnitData).
    if (after.type==BWAPI::UnitTypes::Terran_Ghost && after.order==BWAPI::Orders::NukeTrack) {
      const int tx=after.orderTargetPositionX, ty=after.orderTargetPositionY;
      const int tile_x=tx/32, tile_y=ty/32;
      bool tile_vis=tile_x>=0 && tile_y>=0 && tile_x<data->mapWidth && tile_y<data->mapHeight &&
                    data->isVisible[tile_x][tile_y];
      snapshot_events::emit_nuke_detect(hist,true,tile_vis,tx,ty,emit);
    } else if (after.type==BWAPI::UnitTypes::Terran_Ghost) {
      snapshot_events::emit_nuke_detect(hist,false,false,0,0,emit);
    }
    snapshot_events::commit_accessible(hist,st);
    e.was_alive=hist.was_alive; e.accessible=hist.was_accessible;
    e.was_visible=hist.was_visible; e.was_completed=hist.was_completed;
    e.last_type=hist.last_type; e.last_player=hist.last_player;
    e.nuke_detected=hist.nuke_detected;
    if (after.player!=data->self && after.player>=0 && after.player<12 &&
        after.type>=0 && after.type<228) {
      ++data->players[after.player].visibleUnitCount[after.type];
    }
  }
  for (size_t id=0;id<entries.size();++id) {
    auto& e=entries[id];
    if (e.accessible && !e.seen) {
      snapshot_events::UnitHistory hist{
          e.was_alive,e.accessible,e.was_visible,e.was_completed,
          e.last_type,e.last_player,e.nuke_detected};
      snapshot_events::emit_leave({},hist,static_cast<int>(id),e.alive,emit);
      data->units[id].exists=false;
      data->units[id].recentlyAttacked=false;
      e.accessible=false; e.was_visible=false;
      e.nuke_detected=hist.nuke_detected;
      e.last_damage_frame=-1;
    }
    // Fog-only alive units: mark was_alive so later Discover skips UnitCreate.
    if (e.alive && !e.seen) e.was_alive=true;
    else if (!e.alive) {
      e.was_alive=false; e.nuke_detected=false; e.last_damage_frame=-1;
      data->units[id].recentlyAttacked=false;
    }
  }
  if (first) data->initialUnitCount=static_cast<int>(entries.size());
  // BWAPI always appends MatchFrame (including the MatchStart frame).
  snapshot_events::emit_match_frame(emit);
  update_bullets();
  return true;
}
void Snapshot::update_players(uint32_t g) {
  data->playerCount=12; data->forceCount=data->gameType==BWAPI::GameTypes::Top_vs_Bottom?3:1;
  if(data->forceCount==3) {
    std::strcpy(data->forces[1].name,"Top");std::strcpy(data->forces[2].name,"Bottom");
  }
  for (unsigned i=0;i<12;++i) {
    auto& p=data->players[i]; const auto raw=scr::players()+i*P::size;
    p={}; text(p.name,raw+P::name,25);
    p.race=read<uint8_t>(raw+P::race); p.type=read<uint8_t>(raw+P::player_type); p.isNeutral=i==11;
    p.isParticipating=i<8 && (p.type==BWAPI::PlayerTypes::Player || p.type==BWAPI::PlayerTypes::Computer);
    // BWAPI PlayerImpl: PlayerLeft / ComputerLeft ⇒ leftGame.
    p.leftGame=snapshot_events::player_left_type(p.type);
    if(p.isParticipating && data->forceCount==3) {
      const auto team=read<uint8_t>(raw+P::team);p.force=team<=2?team:0;
    }
    p.color=i; p.startLocationX=p.startLocationY=-1;
    for (unsigned j=0;j<12;++j) {
      const bool other_participates=j<8 && session_participant(read<uint8_t>(scr::players()+j*P::size+P::player_type));
      p.isAlly[j]=i==j || (p.isParticipating && other_participates && read<uint8_t>(g+G::alliances+i*12+j)!=0);
      p.isEnemy[j]=p.isParticipating && other_participates && !p.isAlly[j];
    }
    if (data->enemy<0 && p.isParticipating && i!=unsigned(data->self) && p.isEnemy[data->self]) data->enemy=i;
    if (i<8) {
      auto x=read<uint16_t>(g+G::start_position+i*4),y=read<uint16_t>(g+G::start_position+i*4+2);
      if (i==unsigned(data->self) && x && y) {
        snapshot_map::start_tile_from_pixel(x,y,p.startLocationX,p.startLocationY);
      }
      auto victory=read<uint8_t>(g+G::victory_state+i);
      p.isDefeated=victory==1; p.isVictorious=victory==3;
    }
    if (i!=unsigned(data->self)) continue;
    p.minerals=read<uint32_t>(g+G::minerals+i*4); p.gas=read<uint32_t>(g+G::gas+i*4);
    p.gatheredMinerals=read<uint32_t>(g+96+i*4); p.gatheredGas=read<uint32_t>(g+144+i*4);
    for(unsigned race=0;race<3;++race) {
      auto s=g+G::supplies+race*layout::Supplies::size;
      p.supplyTotal[race]=std::min(read<uint32_t>(s+i*4),read<uint32_t>(s+96+i*4));
      p.supplyUsed[race]=read<uint32_t>(s+48+i*4);
    }
    for(unsigned type=0;type<228;++type) {
      p.allUnitCount[type]=read<uint32_t>(g+G::all_units_count+(type*12+i)*4);
      p.completedUnitCount[type]=read<uint32_t>(g+G::completed_units_count+(type*12+i)*4);
      p.deadUnitCount[type]=read<uint32_t>(g+G::deaths+(type*12+i)*4);
      p.killedUnitCount[type]=read<uint32_t>(g+G::unit_kills+(type*12+i)*4);
      p.visibleUnitCount[type]=p.allUnitCount[type];
      p.isUnitAvailable[type]=read<uint8_t>(g+G::unit_availability+i*228+type)!=0;
    }
    // Memory holds SC(24)+BW(20)=44 research bits; Nuclear_Strike is special.
    for(unsigned tech=0;tech<44;++tech) {
      auto offset=tech<24 ? G::tech_level_sc+i*24+tech:G::tech_level_bw+i*20+tech-24;
      auto available=tech<24 ? G::tech_availability_sc+i*24+tech:G::tech_availability_bw+i*20+tech-24;
      p.hasResearched[tech]=read<uint8_t>(g+offset)!=0; p.isResearchAvailable[tech]=read<uint8_t>(g+available)!=0;
      p.isResearching[tech]=(read<uint8_t>(g+G::tech_in_progress+i*6+tech/8) & (1u<<(tech%8)))!=0;
      // BWAPI PlayerImpl: whatResearches()==None ⇒ always researched.
      if (snapshot_convert::tech_always_researched(static_cast<int>(tech)))
        p.hasResearched[tech]=true;
    }
    // BWAPI: Nuclear_Strike mirrors Nuclear Missile unit availability.
    p.hasResearched[BWAPI::TechTypes::Enum::Nuclear_Strike]=
        p.isUnitAvailable[BWAPI::UnitTypes::Enum::Terran_Nuclear_Missile]!=0;
    for(unsigned upgrade=0;upgrade<61;++upgrade) {
      auto level=upgrade<46 ? G::upgrade_level_sc+i*46+upgrade:G::upgrade_level_bw+i*15+upgrade-46;
      auto limit=upgrade<46 ? G::upgrade_limit_sc+i*46+upgrade:G::upgrade_limit_bw+i*15+upgrade-46;
      p.upgradeLevel[upgrade]=read<uint8_t>(g+level); p.maxUpgradeLevel[upgrade]=read<uint8_t>(g+limit);
      p.isUpgrading[upgrade]=(read<uint8_t>(g+G::upgrade_in_progress+i*8+upgrade/8)&(1u<<(upgrade%8)))!=0;
    }
  }
}
void Snapshot::update_map(uint32_t g,bool first) {
  if(first) {
    text(data->mapName,g+G::map_title,32); text(data->mapPathName,g+G::map_path,260);
    std::strcpy(data->mapFileName,data->mapPathName);
    // Rematch reuses the same shared GameData. Without clearing the count,
    // start locations append across matches and BWEM sees duplicated / stale
    // starts (assignStartingLocations / Graph.computeDistances asserts).
    data->startLocationCount=0;
    data->mapHash[0]='\0';
    for (unsigned i=0;i<8;++i) {
      auto x=read<uint16_t>(g+G::start_position+i*4),y=read<uint16_t>(g+G::start_position+i*4+2);
      if (!x || !y) continue;
      auto& s=data->startLocations[data->startLocationCount++];
      snapshot_map::start_tile_from_pixel(x,y,s.x,s.y);
    }
    // BWAPI region mesh (SAIPathing) is not exposed by SCR. Without
    // mapTileRegionId/regionCount, JBWAPI getRegionAt returns null and hasPath
    // is always false → canBuildHere rejects every worker build (PW class B).
    // regions1 shim: one accessible island covering the map (same islandID).
    // Not full BW choke/island fidelity — enough for hasPath same-group checks.
    data->regionCount=1;
    auto shim=snapshot_map::one_island_shim(data->mapWidth,data->mapHeight);
    auto& r=data->regions[0];
    std::memset(&r,0,sizeof(r));
    r.id=shim.id;
    r.islandID=shim.island_id;
    r.center_x=shim.center_x;
    r.center_y=shim.center_y;
    r.leftMost=shim.left;
    r.topMost=shim.top;
    r.rightMost=shim.right;
    r.bottomMost=shim.bottom;
    r.neighborCount=shim.neighbor_count;
    r.isAccessible=shim.accessible;
    r.isHigherGround=shim.higher_ground;
    for(int y=0;y<data->mapHeight;++y)
      for(int x=0;x<data->mapWidth;++x)
        data->mapTileRegionId[x][y]=0;
  }
  auto flags=scr::map_tile_flags(),tiles=scr::tileset_indexed_map_tiles(),cv5=scr::tileset_cv5(),vf4=scr::minitile_data();
  if (!flags || !tiles || !cv5 || !vf4) throw std::runtime_error("Missing SCR terrain bindings");
  for(int y=0;y<data->mapHeight;++y) for(int x=0;x<data->mapWidth;++x) {
    auto f=read<uint32_t>(flags+4*(y*data->mapWidth+x));
    data->isVisible[x][y]=snapshot_map::is_visible(f,data->self);
    data->isExplored[x][y]=snapshot_map::is_explored(f,data->self);
    data->hasCreep[x][y]=snapshot_map::has_creep(f,data->self);
    data->isOccupied[x][y]=snapshot_map::is_occupied(f,data->self);
    if (!first) continue;
    data->isBuildable[x][y]=snapshot_map::is_buildable(f);
    data->getGroundHeight[x][y]=snapshot_map::ground_height(f);
    auto tile=read<uint16_t>(tiles+2*(y*data->mapWidth+x));
    auto mega=read<uint16_t>(cv5+(tile>>4)*52+20+(tile&15)*2);
    for(int my=0;my<4;++my) for(int mx=0;mx<4;++mx) {
      int wx=x*4+mx,wy=y*4+my;
      const bool mini=(read<uint16_t>(vf4+mega*32+(my*4+mx)*2)&1)!=0;
      data->isWalkable[wx][wy]=snapshot_map::is_walkable(wx,wy,data->mapWidth,data->mapHeight,mini);
    }
  }
}
void Snapshot::update_unit(int id) {
  auto p=entries[id].pointer; auto& d=data->units[id]; const auto old=d; d={}; d.id=id;
  auto byte=[p](size_t o){return read<uint8_t>(p+o);}; auto word=[p](size_t o){return read<uint16_t>(p+o);};
  auto ptr=[p](size_t o){return read<uint32_t>(p+o);}; auto relation=[&](size_t o){return known_id(ptr(o));};
  auto flags=ptr(U::flags); auto sprite=ptr(12); auto visibility=read<uint8_t>(sprite+12);
  // Visibility above used the real owner; Pluto sees allies as neutral (team_view.h).
  d.player=team_view::presented_owner(byte(U::player),ally_slots,ally_as_neutral); d.type=word(U::unit_id);
  if(d.type>=176 && d.type<=178) d.type=BWAPI::UnitTypes::Resource_Mineral_Field;
  BWAPI::UnitType type(d.type);
  d.positionX=word(40); d.positionY=word(42);
  d.hitPoints=snapshot_convert::ceil256(read<int32_t>(p+8));
  d.lastHitPoints=old.hitPoints;
  // BWAPI: shields only meaningful when maxShields>0; ceil(shieldPoints/256).
  d.shields=type.maxShields()>0 ? snapshot_convert::ceil256(static_cast<int>(ptr(U::shields))) : 0;
  d.exists=true; d.isCompleted=(flags&1)!=0;
  d.isBurrowed=(flags&0x10)!=0; d.isCloaked=(flags&0x200)!=0 && !d.isBurrowed;
  // RequiresDetection (0x100): own units always detected; else detection bitmask.
  d.isDetected=d.player==data->self || !(flags&0x100) || (ptr(U::detection_status)&(1u<<data->self));
  for(int i=0;i<8;++i) d.isVisible[i]=d.player==i || ((visibility&(1u<<i))!=0);
  d.angle=((int(byte(33))-64+256)%256)*3.14159265358979323846/128.0;
  d.velocityX=read<int32_t>(p+64)/256.; d.velocityY=read<int32_t>(p+68)/256.;
  d.order=byte(U::order); d.secondaryOrder=byte(U::secondary_order);
  d.target=relation(20); d.targetPositionX=word(16); d.targetPositionY=word(18);
  d.orderTarget=relation(U::order_target+4); d.orderTargetPositionX=word(U::order_target); d.orderTargetPositionY=word(U::order_target+2);
  d.buildUnit=relation(236);
  // Addon: BWAPI prefers currentBuildUnit when it is an addon, else building.addon.
  d.addon=-1;
  if(type.isBuilding()) {
    const auto try_addon=[&](uint32_t raw){
      if(!raw) return;
      const auto bt=BWAPI::UnitType(read<uint16_t>(raw+U::unit_id));
      if(bt.isAddon()) d.addon=known_id(raw);
    };
    try_addon(ptr(236));
    if(d.addon<0) try_addon(ptr(192));
  }
  d.nydusExit=d.type==BWAPI::UnitTypes::Zerg_Nydus_Canal?relation(208):-1;
  d.transport=(flags&0x60)?relation(U::related):-1;
  d.hatchery=d.type==BWAPI::UnitTypes::Zerg_Larva?relation(U::related):-1;
  d.carrier=(d.type==BWAPI::UnitTypes::Protoss_Interceptor || d.type==BWAPI::UnitTypes::Protoss_Scarab)?relation(192):-1;
  d.powerUp=type.isWorker()?relation(192):-1; d.rallyUnit=-1;
  d.isAccelerating=(byte(32)&2)!=0; d.isBraking=(byte(32)&4)!=0; d.isMoving=(byte(32)&3)!=0 || d.order==BWAPI::Orders::Move;
  d.isLifted=(flags&4)!=0 && type.isBuilding(); d.isInterruptible=(flags&0x1000)==0;
  // StatusFlags::Invincible (0x04000000). Refineries/Extractors/Assimilators are
  // attackable UnitTypes, but SCR may leave the geyser's Invincible bit set after
  // morph — JBWAPI canAttackUnit then returns Unable_To_Hit and PurpleWave only
  // Move/Attack_Moves nearby (live: last Terran_Refinery circle stall).
  d.isInvincible=type.isRefinery() ? false
      : (type.isInvincible() || (flags&0x4000000)!=0);
  d.isHallucination=(flags&0x40000000)!=0;
  d.isPowered=!(type.getRace()==BWAPI::Races::Protoss && type.isBuilding() && (flags&0x400));
  d.isUnderStorm=byte(U::is_under_storm)!=0; d.isParasited=byte(U::parasited_by_players)!=0;
  d.isBlind=byte(U::is_blind)!=0; d.isGathering=type.isWorker() && (flags&0x800000)!=0;
  d.carryResourceType=type.isWorker()?byte(U::carried_powerup_flags):0;
  d.isBeingGathered=type.isResourceContainer() && (byte(211)!=0 || ptr(212)!=0);
  d.resources=type.isResourceContainer()?word(208):0; d.resourceGroup=type.isResourceContainer()?byte(216):0;
  d.groundWeaponCooldown=byte(U::ground_cooldown); d.airWeaponCooldown=byte(U::air_cooldown); d.spellCooldown=byte(U::spell_cooldown);
  d.killCount=byte(U::kills); d.acidSporeCount=byte(U::acid_spore_count);
  // Hangar / mine counts: canAccessDetected (visible units), not self-only.
  snapshot_convert::fill_fighter_counts(d, d.type, byte(U::carrier_in_hanger_count),
                                         byte(U::carrier_out_hanger_count));
  if(d.type==BWAPI::UnitTypes::Terran_Vulture || d.type==BWAPI::UnitTypes::Hero_Jim_Raynor_Vulture)
    d.spiderMineCount=byte(192);
  if(d.type==BWAPI::UnitTypes::Terran_Nuclear_Silo) d.hasNuke=byte(U::silo_ready)!=0;
  d.defenseMatrixPoints=word(U::defensive_matrix_dmg)/256;
  d.defenseMatrixTimer=byte(U::matrix_timer); d.ensnareTimer=byte(U::ensnare_timer); d.irradiateTimer=byte(U::irradiate_timer);
  d.lockdownTimer=byte(U::lockdown_timer); d.maelstromTimer=byte(U::maelstrom_timer); d.orderTimer=byte(U::order_timer);
  d.plagueTimer=byte(U::plague_timer); d.removeTimer=word(U::death_timer); d.stasisTimer=byte(U::stasis_timer); d.stimTimer=byte(U::stim_timer);
  d.isMorphing=d.order==BWAPI::Orders::ZergBirth || d.order==BWAPI::Orders::ZergBuildingMorph || d.order==BWAPI::Orders::ZergUnitMorph || d.order==BWAPI::Orders::Enum::IncompleteMorphing;
  if(d.isMorphing) d.isCompleted=false;
  d.buildType=BWAPI::UnitTypes::None; d.tech=BWAPI::TechTypes::None; d.upgrade=BWAPI::UpgradeTypes::None;
  // Inside access (own units): energy, queues, remaining* times, rally.
  if(d.player==data->self) {
    d.energy=type.isSpellcaster()?snapshot_convert::ceil256(word(U::energy)):0;
    unsigned slot=byte(U::current_build_slot)%5;
    for(unsigned n=0;n<5;++n) { int queued=word(U::build_queue+((slot+n)%5)*2); if(queued>=228)break; d.trainingQueue[d.trainingQueueCount++]=queued; }
    d.isTraining=type.canProduce() && !(type.getRace()==BWAPI::Races::Zerg && type.isResourceDepot()) && d.trainingQueueCount>0;
    if(d.type==BWAPI::UnitTypes::Terran_Nuclear_Silo && d.secondaryOrder==BWAPI::Orders::Train) {
      d.isTraining=true;
      d.trainingQueue[0]=BWAPI::UnitTypes::Terran_Nuclear_Missile;
      d.trainingQueueCount=1;
    }
    if(!d.isCompleted) { d.buildType=d.isMorphing && d.trainingQueueCount ? d.trainingQueue[0]:d.type; d.remainingBuildTime=word(U::remaining_build_time); }
    if(d.isMorphing || d.order==BWAPI::Orders::PlaceBuilding || d.order==BWAPI::Orders::Enum::PlaceProtossBuilding || d.order==BWAPI::Orders::Enum::DroneLand)
      d.buildType=d.trainingQueueCount?d.trainingQueue[0]:d.type;
    if(d.order==BWAPI::Orders::Enum::IncompleteBuilding || d.order==BWAPI::Orders::Enum::IncompleteWarping)
      d.buildType=d.type;
    if(d.buildUnit>=0) {
      const uint32_t build_raw = raw_unit(d.buildUnit);
      if(build_raw) {
        d.remainingTrainTime=read<uint16_t>(build_raw+U::remaining_build_time);
        if(d.order==BWAPI::Orders::ConstructingBuilding)
          d.buildType=read<uint16_t>(build_raw+U::unit_id);
      }
    }
    if(d.order==BWAPI::Orders::ResearchTech) {
      d.tech=byte(U::building_tech_type);
      d.remainingResearchTime=word(U::building_upgrade_research_time);
    }
    if(d.order==BWAPI::Orders::Upgrade) {
      d.upgrade=byte(U::building_upgrade_type);
      d.remainingUpgradeTime=word(U::building_upgrade_research_time);
    }
    if(type.canProduce()) {
      d.rallyPositionX=word(248); d.rallyPositionY=word(250); d.rallyUnit=relation(252);
    }
    if(type.producesLarva())
      d.remainingTrainTime=byte(U::building_larva_timer)*9+(byte(U::order_wait)+8)%9;
  }
  d.isConstructing=d.isMorphing || d.order==BWAPI::Orders::ConstructingBuilding || d.order==BWAPI::Orders::PlaceBuilding ||
    d.order==BWAPI::Orders::Enum::DroneBuild || d.order==BWAPI::Orders::Enum::DroneStartBuild || d.order==BWAPI::Orders::Enum::DroneLand ||
    d.order==BWAPI::Orders::Enum::PlaceProtossBuilding || d.order==BWAPI::Orders::Enum::CreateProtossBuilding ||
    d.order==BWAPI::Orders::Enum::IncompleteBuilding || d.order==BWAPI::Orders::Enum::IncompleteWarping ||
    d.order==BWAPI::Orders::Enum::IncompleteMorphing ||
    d.order==BWAPI::Orders::BuildNydusExit || d.order==BWAPI::Orders::BuildAddon || d.secondaryOrder==BWAPI::Orders::BuildAddon ||
    (!d.isCompleted && d.buildUnit>=0);
  // BWAPI: training/constructing/morphing/research/upgrade ⇒ not idle.
  if(d.isTraining || d.isConstructing || d.isMorphing ||
     d.order==BWAPI::Orders::ResearchTech || d.order==BWAPI::Orders::Upgrade)
    d.isIdle=false;
  else
    d.isIdle=d.order==BWAPI::Orders::PlayerGuard || d.order==BWAPI::Orders::Guard ||
      d.order==BWAPI::Orders::Stop || d.order==BWAPI::Orders::PickupIdle || d.order==BWAPI::Orders::Nothing ||
      d.order==BWAPI::Orders::Medic || d.order==BWAPI::Orders::Carrier || d.order==BWAPI::Orders::Reaver ||
      d.order==BWAPI::Orders::Critter || d.order==BWAPI::Orders::Neutral || d.order==BWAPI::Orders::TowerGuard ||
      d.order==BWAPI::Orders::Burrowed || d.order==BWAPI::Orders::NukeTrain || d.order==BWAPI::Orders::Larva;
  d.isAttacking=d.order==BWAPI::Orders::Enum::Attack1 || d.order==BWAPI::Orders::AttackUnit || d.order==BWAPI::Orders::Enum::TowerAttack;
  d.isStartingAttack=d.groundWeaponCooldown>old.groundWeaponCooldown || d.airWeaponCooldown>old.airWeaponCooldown;
  // BWAPI-style isAttackFrame: CSprite::mainGraphic → CImage::anim
  // (GndAttkInit/Rpt, AirAttkInit/Rpt). Offsets verified SC:R 1.23.10.13515.
  // Optional live dump: PLUTO_DIAG_ISATTACKFRAME=1 → bridge.log (zero cost unset).
  if (isattackframe_diag::enabled()) {
    isattackframe_diag::maybe_dump(
        data->frameCount, id, d.type, p, sprite, d.groundWeaponCooldown,
        old.groundWeaponCooldown, d.airWeaponCooldown, old.airWeaponCooldown);
  }
  // Case B bullets discovery: remember ranged attack starts for PLUTO_DIAG_BULLETS.
  if (bullets_diag::enabled() &&
      bullets_diag::is_attack_start(d.groundWeaponCooldown, old.groundWeaponCooldown,
                                    d.airWeaponCooldown, old.airWeaponCooldown)) {
    bullets_diag::note_attack_start(data->frameCount, id, d.type, p, d.positionX,
                                    d.positionY);
  }
  bool have_primary_anim=false;
  uint8_t primary_anim=0;
  if(sprite!=0){
    const auto main_graphic=read<uint32_t>(sprite+layout::Sprite::main_graphic);
    if(main_graphic!=0){
      primary_anim=read<uint8_t>(main_graphic+layout::Image::anim);
      have_primary_anim=true;
    }
  }
  d.isAttackFrame=snapshot_convert::compute_is_attack_frame(
      d.isStartingAttack,have_primary_anim,primary_anim);
  d.buttonset=word(U::buttons);
  // isUnderAttack ← UnitData.recentlyAttacked (JBWAPI/BWAPI). Prefer SCR
  // lastEventColor/Timer (layout minimap_draw_*); also keep a 48-frame window
  // from HP/shield drops so Remaster still lights under-attack if event bytes
  // disagree. New units: old.exists false ⇒ no false drop; rematch recreates
  // Snapshot (Entry.last_damage_frame defaults -1).
  {
    auto& e=entries[static_cast<size_t>(id)];
    e.last_damage_frame=snapshot_convert::bump_last_damage_frame(
        data->frameCount,e.last_damage_frame,old.exists!=0,
        old.hitPoints,d.hitPoints,old.shields,d.shields);
    const bool from_event=snapshot_convert::recently_attacked_from_event(
        byte(U::minimap_draw_color),byte(U::minimap_draw_counter));
    const bool from_damage=snapshot_convert::recently_attacked_from_damage(
        data->frameCount,e.last_damage_frame);
    d.recentlyAttacked=from_event||from_damage;
  }
}
void Snapshot::update_bullets() {
  // Live fill from 100-slot CBullet pool (pool_base from first_free_bullet
  // free list at slot_rva 0x00b94a4c). Clears first; unresolved pool or
  // inactive slots → exists=false. CUnit* → unit id via Snapshot entries.
  struct Ctx {
    Snapshot* self;
  } ctx{this};
  bullets_reader::fill_from_pool(
      data->bullets,
      [](void* p, std::uint32_t cunit) -> int {
        auto* s = static_cast<Ctx*>(p)->self;
        if (!cunit || !s) return -1;
        for (std::size_t i = 0; i < s->entry_count(); ++i) {
          if (s->entry_info(static_cast<int>(i)).pointer == cunit)
            return static_cast<int>(i);
        }
        return -1;
      },
      &ctx, data->self, data->frameCount);
  // Optional discovery dump: PLUTO_DIAG_BULLETS=1 → bridge.log (zero cost unset).
  if (bullets_diag::enabled()) {
    const auto unit_slot = static_cast<std::uint32_t>(scr::addr(0x10436a4u));
    // Full .data scan first (uses attack notes); then ±slot dump (clears notes).
    bullets_diag::maybe_data_scan(data->frameCount, unit_slot);
    bullets_diag::maybe_dump(data->frameCount, unit_slot);
  }
}
