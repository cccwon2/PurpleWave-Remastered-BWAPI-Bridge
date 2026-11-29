#pragma once
#include <array>
#include <cstdint>

struct Session {
  bool multiplayer=false, replay=false, custom_singleplayer=false;
  uint16_t game_type=0;
  unsigned self=8;
  std::array<uint8_t,8> players{};
  std::array<std::array<uint8_t,8>,8> alliances{};
};
inline bool session_participant(uint8_t type) {return type==1 || type==2;}
inline unsigned session_participant_count(const Session& s) {
  unsigned count=0;for(auto type:s.players)count+=session_participant(type);return count;
}
inline bool session_has_local_ally(const Session& s) {
  if(s.self>=8)return false;
  for(unsigned i=0;i<8;++i)if(i!=s.self && session_participant(s.players[i]) &&
    (s.alliances[s.self][i] || s.alliances[i][s.self]))return true;
  return false;
}
inline unsigned session_local_ally_count(const Session& s) {
  if(s.self>=8)return 0;
  unsigned count=0;
  for(unsigned i=0;i<8;++i)if(i!=s.self && session_participant(s.players[i]) &&
    (s.alliances[s.self][i] || s.alliances[i][s.self]))++count;
  return count;
}
inline unsigned session_opponent_count(const Session& s) {
  if(s.self>=8)return 0;
  unsigned count=0;
  for(unsigned i=0;i<8;++i)if(i!=s.self && session_participant(s.players[i]) &&
    !(s.alliances[s.self][i] || s.alliances[i][s.self]))++count;
  return count;
}
inline const char* session_rejection(const Session& s,bool allow_multiplayer,bool challenge=false,bool team=false) {
  if(s.replay)return "replay";
  if(s.self>=8)return "local_observer";
  // Melee (2), One on One (4), and Top vs Bottom (15) are admitted by default.
  // Team mode widens Melee/TvB to allied 2-8 participant lobbies; challenge
  // additionally admits Free For All (3). Outside team/challenge, TvB still
  // requires exactly two participants and no local allies (1v1 LAN path).
  if(s.game_type!=2 && s.game_type!=4 && s.game_type!=15 && !(challenge && s.game_type==3))
    return "unsupported_game_type";
  if(s.players[s.self]!=2)return "local_slot_not_player";
  unsigned participants=0,computers=0;
  for(auto type:s.players){participants+=session_participant(type);computers+=(type==1);}
  const bool multi_side=challenge||team;
  if(multi_side ? participants<2 : participants!=2)return multi_side?"requires_opponent":"requires_two_players";
  // Outside team mode the pinned 1v1 pipeline keeps rejecting local allies.
  // Team mode instead lets the snapshot's live alliance matrix stay
  // authoritative: allies are classified non-enemy there, while Pluto still
  // faces the first enemy with its trained 1v1 opponent view.
  if(!team && session_has_local_ally(s))return "local_allies_not_supported";
  if(s.multiplayer)return allow_multiplayer?nullptr:"multiplayer_not_enabled";
  if(!s.custom_singleplayer)return "requires_custom_game";
  if(computers!=(multi_side?participants-1:1))return multi_side?"offline_requires_computers":"offline_requires_one_computer";
  return nullptr;
}
inline bool supported_session(const Session& s,bool allow_multiplayer,bool challenge=false,bool team=false) {
  return session_rejection(s,allow_multiplayer,challenge,team)==nullptr;
}
inline const char* session_game_type(uint16_t type) {
  switch(type) {
    case 2:return "Melee";
    case 3:return "Free For All";
    case 4:return "One on One";
    case 10:return "Use Map Settings";
    case 15:return "Top vs Bottom";
    default:return "Other";
  }
}
