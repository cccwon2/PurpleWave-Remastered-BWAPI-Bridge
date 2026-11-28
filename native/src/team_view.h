#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// Team-mode representation of Pluto's allies (team_ally_view_v1).
//
// Pluto's pinned 1v1 model only knows "self", "enemy" and "neutral". The
// 2026-11-05 Fighting Spirit 2v2 replay showed it treating allied SCVs, depots
// and the allied Command Center as enemy targets: 93 right-clicks (converted to
// "follow" by the engine) and 7 explicit AttackUnit orders on allied units while
// the ally asked for help. This header holds the pure decisions used by the
// bridge so they can be unit tested without the game:
//
//  * Observation: allied units are presented to Pluto as neutral (player 11)
//    in both the BWAPI snapshot and the 1.16 legacy memory view. They keep
//    occupying space (build placement and pathing stay correct) but are no
//    longer "enemy" to a model that only distinguishes self/enemy/neutral.
//  * Commands: right-click and hostile targeted orders whose target is owned by
//    an ally are dropped before they reach the game, as a second line of
//    defence. Beneficial orders (repair, medic heal, shield recharge) pass.
//
// Enemy information is not changed: hidden enemy units stay hidden.
namespace team_view {

constexpr uint8_t neutral_player=11;
constexpr const char* revision="team_ally_view_v1";
constexpr const char* guard_revision="ally_target_guard_v1";

inline bool participant(uint8_t player_type){return player_type==1 || player_type==2;}

// Allies of `self` among the 8 player slots. Either alliance direction counts,
// matching session_has_local_ally(). Self and neutral are never allies.
template<class Alliance>
std::array<bool,12> allies_of(unsigned self,const std::array<uint8_t,8>& player_types,Alliance alliance) {
  std::array<bool,12> allies{};
  if(self>=8)return allies;
  for(unsigned j=0;j<8;++j) {
    if(j==self || !participant(player_types[j]))continue;
    allies[j]=alliance(self,j)!=0 || alliance(j,self)!=0;
  }
  return allies;
}

inline uint8_t presented_owner(uint8_t owner,const std::array<bool,12>& allies,bool enabled) {
  if(!enabled || owner>=12)return owner;
  return allies[owner]?neutral_player:owner;
}

inline unsigned ally_count(const std::array<bool,12>& allies) {
  unsigned n=0;for(bool a:allies)n+=a;return n;
}

// BWAPI order ids that help the target and are therefore allowed on allies.
constexpr uint8_t order_repair=34;
constexpr uint8_t order_recharge_shields_unit=66;
constexpr uint8_t order_medic_heal=176;

inline bool beneficial_order(uint8_t order) {
  return order==order_repair || order==order_recharge_shields_unit || order==order_medic_heal;
}

// Legacy 1.16 gameplay opcodes carrying a unit target:
//   0x14 right-click      [op][x2][y2][target2][type2][queued1]          10 bytes
//   0x15 targeted order   [op][x2][y2][target2][type2][order1][queued1]  11 bytes
inline bool targets_unit(const uint8_t* packet,unsigned size) {
  if(size>=10 && packet[0]==0x14)return true;
  if(size>=11 && packet[0]==0x15)return true;
  return false;
}
inline uint16_t target_handle(const uint8_t* packet) {
  return static_cast<uint16_t>(packet[5]|(uint16_t(packet[6])<<8));
}
inline uint8_t target_order(const uint8_t* packet) {
  return packet[0]==0x15?packet[9]:0;
}

// True when a legacy command must not be sent because it would chase or attack
// an allied unit. `target_owner` is the real (not relabelled) game owner.
inline bool blocks_ally_target(const uint8_t* packet,unsigned size,uint8_t target_owner,
    const std::array<bool,12>& allies) {
  if(!targets_unit(packet,size) || !target_handle(packet))return false;
  if(target_owner>=12 || !allies[target_owner])return false;
  if(packet[0]==0x15 && beneficial_order(target_order(packet)))return false;
  return true;
}

struct Blocked {
  uint8_t opcode=0,order=0,owner=0;
  uint16_t target=0,x=0,y=0;
};

// Copies the legacy command stream without commands that would chase or attack
// an ally. `size_of(bytes,available)` returns one command's size (throwing on
// malformed input, like legacy_command_size); `owner_of(handle)` returns the
// real owner of a legacy handle or 0xff when it is unknown or expired.
template<class SizeOf,class OwnerOf>
std::vector<uint8_t> drop_ally_targets(const uint8_t* bytes,size_t length,const std::array<bool,12>& allies,
    SizeOf size_of,OwnerOf owner_of,std::vector<Blocked>* blocked) {
  std::vector<uint8_t> kept;kept.reserve(length);
  for(size_t offset=0;offset<length;) {
    const uint8_t* p=bytes+offset;const size_t size=size_of(p,length-offset);
    bool drop=false;
    if(targets_unit(p,static_cast<unsigned>(size))) {
      const auto handle=target_handle(p);
      const uint8_t owner=handle?owner_of(handle):uint8_t(0xff);
      drop=blocks_ally_target(p,static_cast<unsigned>(size),owner,allies);
      if(drop && blocked) {
        Blocked b;b.opcode=p[0];b.order=target_order(p);b.owner=owner;b.target=handle;
        b.x=static_cast<uint16_t>(p[1]|(uint16_t(p[2])<<8));b.y=static_cast<uint16_t>(p[3]|(uint16_t(p[4])<<8));
        blocked->push_back(b);
      }
    }
    if(!drop)kept.insert(kept.end(),p,p+size);
    offset+=size;
  }
  return kept;
}

}  // namespace team_view
