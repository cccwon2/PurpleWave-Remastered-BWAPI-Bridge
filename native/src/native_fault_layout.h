#pragma once
#include <cstddef>
#include <cstdint>

namespace native_fault {
constexpr std::uint32_t format_version=1;
constexpr std::uint32_t record_capacity=1024;
enum class Phase : std::uint32_t {
  outside_bridge=0, initialize=1, frame_dispatch=2, snapshot=3, load_bot=4,
  bot_events=5, bot_frame=6, packet_submit=7, overlay=8, original_tick=9
};
#pragma pack(push,4)
struct Header {
  char magic[8]; // PLTAV001
  std::uint32_t version,header_size,record_size,capacity;
  volatile std::int32_t next_index,dropped;
  std::uint32_t process_id,flags;
  std::uint64_t started_filetime;
  std::uint32_t reserved[4];
};
struct Record {
  volatile std::int32_t published;
  std::uint32_t index,code,flags,thread_id;
  std::int32_t frame;
  std::uint32_t phase,operation,address,eip,target,esp,ebp,eax,ebx,ecx,edx,esi,edi,eflags;
  std::uint64_t cycles;
  std::uint32_t parameter_count,reserved[9];
};
#pragma pack(pop)
static_assert(sizeof(Header)==64,"Stable journal header");
static_assert(sizeof(Record)==128,"Stable journal record");
static_assert(offsetof(Header,next_index)==24,"Atomic counter alignment");
static_assert(offsetof(Record,cycles)==80,"Stable cycle counter offset");
constexpr std::size_t journal_size=sizeof(Header)+record_capacity*sizeof(Record);
}
