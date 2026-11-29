# TrainFighter for Interceptor / Scarab (rc7)

Revision: `jbwapi_server_v2_rc7_train_fighter`

## Live symptom

Carriers over enemy with zero Interceptors. Won's `bridge.log`: **546×** packet `1f4900` = Train `0x1F` + le16 type `0x0049` (73 = Interceptor). Encode those (and Scarab) as TrainFighter `0x27`.

## Packet shape

| | Before | After |
|---|---|---|
| Opcode | `0x1F` Train | `0x27` TrainFighter |
| Payload | `le16` unit type | none |
| Select+Train Interceptor (unit id 20) | `09 01 15 00 1f 49 00` | `09 01 15 00 27` |
| Select+Train Scarab (unit id 7) | `09 01 08 00 1f 55 00` | `09 01 08 00 27` |

## Fix

In `native/src/jbwapi_unit_commands.h`, `UCT::Train` emits `0x27` when `extra` is `Protoss_Interceptor` or `Protoss_Scarab` (also when trainer is Carrier/Reaver/heroes). Corrected mismatched UT ids for Carrier/Gantrithor/Warbringer.

Offline coverage: `native/tests/jbwapi_unit_commands_test.cpp`.
