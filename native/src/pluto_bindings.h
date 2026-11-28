#pragma once
#include <cstdint>
// Generated for Pluto v2.0. Do not apply to another release.
// Static address-operand validation only; game compatibility is unverified.
inline constexpr char pluto_binding_release[]="v2.0";
inline constexpr char pluto_binding_sha256[]="603fea2f77a4b652f29b832c2977cf5bc9d83bbcb927febd04499220020ce3bc";
struct PlutoBinding {uint32_t rva;uint32_t expected;};
inline constexpr PlutoBinding pluto_bindings[]={
  {0x14bf,0x00512688}, // 14be: mov eax, dword ptr [0x512688]
  {0x1542,0x005124d8}, // 1540: mov dword ptr [0x5124d8], 0
  {0x154c,0x005124f4}, // 154a: mov dword ptr [0x5124f4], 0
  {0x1556,0x005124dc}, // 1554: mov dword ptr [0x5124dc], 0
  {0x1560,0x005124f8}, // 155e: mov dword ptr [0x5124f8], 0
  {0x156a,0x005124e0}, // 1568: mov dword ptr [0x5124e0], 0
  {0x1574,0x005124fc}, // 1572: mov dword ptr [0x5124fc], 0
  {0x157e,0x005124e4}, // 157c: mov dword ptr [0x5124e4], 0
  {0x1588,0x00512500}, // 1586: mov dword ptr [0x512500], 0
  {0x1592,0x005124e8}, // 1590: mov dword ptr [0x5124e8], 0
  {0x159c,0x00512504}, // 159a: mov dword ptr [0x512504], 0
  {0x15a6,0x005124ec}, // 15a4: mov dword ptr [0x5124ec], 0
  {0x15b0,0x00512508}, // 15ae: mov dword ptr [0x512508], 0
  {0x15ba,0x005124f0}, // 15b8: mov dword ptr [0x5124f0], 0
  {0x15c4,0x0051250c}, // 15c2: mov dword ptr [0x51250c], 0
  {0x64a2,0x0057eee9}, // 649e: movzx eax, byte ptr [eax*4 + 0x57eee9]
  {0x64f0,0x0057eee8}, // 64ed: movzx eax, byte ptr [0x57eee8]
  {0x6503,0x0057eeeb}, // 6501: add ecx, 0x57eeeb
  {0x6a8c,0x0057ef0c}, // 6a89: movzx eax, byte ptr [0x57ef0c]
  {0x6aac,0x0057ef54}, // 6aa9: movzx eax, byte ptr [0x57ef54]
  {0x745d,0x0057fd3c}, // 745a: movzx edx, byte ptr [eax + 0x57fd3c]
  {0x8106,0x0057ef0c}, // 8103: movzx eax, byte ptr [0x57ef0c]
  {0x81d6,0x0057ef30}, // 81d3: movzx eax, byte ptr [0x57ef30]
  {0x8297,0x0057ef0c}, // 8294: movzx eax, byte ptr [0x57ef0c]
  {0x82b3,0x0057ef30}, // 82b0: movzx eax, byte ptr [0x57ef30]
  {0x82d3,0x0057ef78}, // 82d0: movzx eax, byte ptr [0x57ef78]
  {0x842d,0x0057ef30}, // 842a: movzx eax, byte ptr [0x57ef30]
  {0x843f,0x0057ef54}, // 843c: movzx eax, byte ptr [0x57ef54]
  {0x8451,0x0057ef78}, // 844e: movzx eax, byte ptr [0x57ef78]
  {0x8471,0x0057efc0}, // 846e: movzx eax, byte ptr [0x57efc0]
  {0x8488,0x0057efe4}, // 8485: movzx eax, byte ptr [0x57efe4]
  {0x86fa,0x0057ef78}, // 86f7: movzx eax, byte ptr [0x57ef78]
  {0x870c,0x0057ef9c}, // 8709: movzx eax, byte ptr [0x57ef9c]
  {0x8784,0x0057ef54}, // 8781: movzx eax, byte ptr [0x57ef54]
  {0x8796,0x0057ef78}, // 8793: movzx eax, byte ptr [0x57ef78]
  {0x87a8,0x0057ef9c}, // 87a5: movzx eax, byte ptr [0x57ef9c]
  {0x87c8,0x0057efc0}, // 87c5: movzx eax, byte ptr [0x57efc0]
  {0x8a25,0x0057ef9c}, // 8a22: movzx eax, byte ptr [0x57ef9c]
  {0x8a41,0x0057ef54}, // 8a3e: movzx eax, byte ptr [0x57ef54]
  {0x8a61,0x0057ef9c}, // 8a5e: movzx eax, byte ptr [0x57ef9c]
  {0x8ac7,0x0057eee8}, // 8ac4: movzx eax, byte ptr [0x57eee8]
  {0xae94,0xffa63358}, // ae92: lea ecx, [eax - 0x59cca8]
  {0xaee4,0xffa63358}, // aee2: lea ecx, [eax - 0x59cca8]
  {0xb0b1,0x00654aa0}, // b0af: mov edx, dword ptr [0x654aa0]
  {0xb0c3,0x00596904}, // b0c0: cmp word ptr [0x596904], 4
  {0xb105,0x00485a40}, // b104: mov eax, 0x485a40
  {0xb10c,0x00654aa0}, // b10b: mov eax, dword ptr [0x654aa0]
  {0xb11b,0x00654880}, // b11a: add eax, 0x654880
  {0xb12d,0x00654aa0}, // b12b: add dword ptr [0x654aa0], esi
  {0xb846,0x0059688c}, // b844: mov edx, dword ptr [0x59688c]
  {0xb89c,0x00654880}, // b89a: add edx, 0x654880
  {0xb8ae,0x00654aa0}, // b8ac: add dword ptr [0x654aa0], esi
  {0xbfbc,0x0057f23c}, // bfbb: mov eax, dword ptr [0x57f23c]
  {0xbfc9,0x0057f1d4}, // bfc6: movsx eax, word ptr [0x57f1d4]
  {0xbfd6,0x0057f1d6}, // bfd3: movsx edx, word ptr [0x57f1d6]
  {0xc017,0x0064dec4}, // c015: mov ebx, dword ptr [0x64dec4]
  {0xc10d,0x00628430}, // c10b: mov ebx, dword ptr [0x628430]
  {0xc651,0x00654aa0}, // c64f: mov edx, dword ptr [0x654aa0]
  {0xc663,0x00596904}, // c660: cmp word ptr [0x596904], 4
  {0xc6a5,0x00485a40}, // c6a4: mov eax, 0x485a40
  {0xc6ac,0x00654aa0}, // c6ab: mov eax, dword ptr [0x654aa0]
  {0xc6bb,0x00654880}, // c6ba: add eax, 0x654880
  {0xc6cd,0x00654aa0}, // c6cb: add dword ptr [0x654aa0], esi
  {0xcbce,0x0059688c}, // cbcc: mov edx, dword ptr [0x59688c]
  {0xceec,0x00654880}, // ceea: add edx, 0x654880
  {0xcefe,0x00654aa0}, // cefc: add dword ptr [0x654aa0], esi
  {0x30980,0x0058d2b0}, // 3097c: movzx eax, byte ptr [eax + edx + 0x58d2b0]
  {0x30cda,0x0058d2b0}, // 30cd6: movzx eax, byte ptr [eax + edx + 0x58d2b0]
  {0x30d29,0x0058d2b0}, // 30d25: movzx eax, byte ptr [eax + edx + 0x58d2b0]
  {0x30d6e,0x0058d2bf}, // 30d6b: movzx eax, byte ptr [eax + 0x58d2bf]
  {0x312c0,0x0058d2c0}, // 312be: cmp byte ptr [eax + 0x58d2c0], 0
  {0x3143b,0x0059cd4d}, // 31438: movzx eax, byte ptr [edx + 0x59cd4d]
  {0x31441,0x0059cca8}, // 3143f: add edx, 0x59cca8
  {0x318c5,0x0058f334}, // 318c3: cmp byte ptr [edx + 0x58f334], 0
  {0x31e5c,0x0058f2fe}, // 31e58: movzx eax, byte ptr [eax + ecx + 0x58f2fe]
  {0x31e82,0x0058f2fe}, // 31e7e: movzx eax, byte ptr [eax + ecx + 0x58f2fe]
  {0x31ea6,0x0058d2ce}, // 31ea4: cmp byte ptr [eax + 0x58d2ce], 0
  {0x32007,0x0058d2d1}, // 32005: cmp byte ptr [eax + 0x58d2d1], 0
  {0x32685,0x0057f0f0}, // 32682: cmp dword ptr [eax*4 + 0x57f0f0], edi
  {0x32699,0x0057f120}, // 32696: cmp dword ptr [eax*4 + 0x57f120], edi
  {0x326dd,0x00582174}, // 326da: mov edx, dword ptr [eax*4 + 0x582174]
  {0x326e4,0x00582204}, // 326e1: add edx, dword ptr [eax*4 + 0x582204]
  {0x326eb,0x00582234}, // 326e8: mov ecx, dword ptr [eax*4 + 0x582234]
  {0x326f4,0x005821d4}, // 326f1: mov edx, dword ptr [eax*4 + 0x5821d4]
  {0x32700,0x005821a4}, // 326fd: mov edx, dword ptr [eax*4 + 0x5821a4]
  {0x32707,0x00582144}, // 32704: cmp dword ptr [eax*4 + 0x582144], edx
  {0x3270f,0x00582144}, // 3270b: cmovle edx, dword ptr [eax*4 + 0x582144]
  {0x32716,0x00582294}, // 32713: add edi, dword ptr [eax*4 + 0x582294]
  {0x32729,0x00582264}, // 32726: mov edx, dword ptr [eax*4 + 0x582264]
  {0x32730,0x005822c4}, // 3272d: mov eax, dword ptr [eax*4 + 0x5822c4]
  {0x327be,0x0057f0f0}, // 327bb: cmp dword ptr [ebx*4 + 0x57f0f0], ecx
  {0x327ce,0x0057f120}, // 327cb: cmp dword ptr [ebx*4 + 0x57f120], eax
  {0x32860,0x0057f0f0}, // 3285d: cmp dword ptr [ebx*4 + 0x57f0f0], ecx
  {0x32870,0x0057f120}, // 3286d: cmp dword ptr [ebx*4 + 0x57f120], eax
  {0x328fb,0x0057f0f0}, // 328f8: cmp dword ptr [ebx*4 + 0x57f0f0], edx
  {0x3290b,0x0057f120}, // 32908: cmp dword ptr [ebx*4 + 0x57f120], eax
  {0x329a7,0x0058d2b0}, // 329a3: movzx eax, byte ptr [ebx + eax + 0x58d2b0]
  {0x329c7,0x0057f0f0}, // 329c4: cmp dword ptr [ecx*4 + 0x57f0f0], edx
  {0x329e5,0x0057f120}, // 329e2: cmp dword ptr [ecx*4 + 0x57f120], edx
  {0x32f08,0x0057f0f0}, // 32f05: fild dword ptr [ebx*4 + 0x57f0f0]
  {0x32f25,0x0057f120}, // 32f22: fild dword ptr [ebx*4 + 0x57f120]
  {0x32f3d,0x00582204}, // 32f3a: mov eax, dword ptr [ebx*4 + 0x582204]
  {0x32f44,0x00582174}, // 32f41: add eax, dword ptr [ebx*4 + 0x582174]
  {0x32f4b,0x00582294}, // 32f48: add eax, dword ptr [ebx*4 + 0x582294]
  {0x32f7c,0x00582144}, // 32f79: mov ecx, dword ptr [eax*4 + 0x582144]
  {0x32f83,0x005821a4}, // 32f80: mov edx, dword ptr [eax*4 + 0x5821a4]
  {0x32f8a,0x005821d4}, // 32f87: mov ebx, dword ptr [eax*4 + 0x5821d4]
  {0x32f96,0x00582234}, // 32f93: mov ecx, dword ptr [eax*4 + 0x582234]
  {0x32fa4,0x00582264}, // 32fa1: mov edx, dword ptr [eax*4 + 0x582264]
  {0x32fab,0x005822c4}, // 32fa8: mov eax, dword ptr [eax*4 + 0x5822c4]
  {0x331f3,0x0058f2fe}, // 331ef: movzx eax, byte ptr [ebx + eax + 0x58f2fe]
  {0x33871,0x0058f2fe}, // 3386d: movzx eax, byte ptr [eax + ecx + 0x58f2fe]
  {0x33d4c,0x0058d2b0}, // 33d48: movzx edx, byte ptr [eax + edx + 0x58d2b0]
  {0x33d77,0x0058f2fe}, // 33d73: movzx edx, byte ptr [eax + ecx + 0x58f2fe]
  {0x33fd3,0x00628430}, // 33fd1: mov ebx, dword ptr [0x628430]
  {0x340dd,0xffa63358}, // 340db: lea edi, [ebx - 0x59cca8]
  {0x3419b,0x006283ec}, // 34199: mov ebx, dword ptr [0x6283ec]
  {0x341c1,0x006283f4}, // 341bf: mov ebp, dword ptr [0x6283f4]
  {0x34227,0x006d1260}, // 34225: mov esi, dword ptr [0x6d1260]
  {0x34348,0xffa63358}, // 34346: lea ecx, [ebp - 0x59cca8]
  {0x372d3,0x0057f27c}, // 372d0: cmp byte ptr [edx + eax + 0x57f27c], 0
  {0x374b6,0x00586824}, // 374b3: cmp dword ptr [ebp*4 + 0x586824], 0
  {0x37513,0x00586314}, // 37510: cmp dword ptr [ebp*4 + 0x586314], 0
  {0x37538,0x005862b4}, // 37535: cmp dword ptr [ebp*4 + 0x5862b4], 0
  {0x3755d,0x005862b4}, // 3755a: cmp dword ptr [ebp*4 + 0x5862b4], 0
  {0x375ba,0x00586ca4}, // 375b7: cmp dword ptr [ebp*4 + 0x586ca4], 0
  {0x375d5,0x00586ac4}, // 375d2: cmp dword ptr [ebp*4 + 0x586ac4], 0
  {0x375f0,0x00586af4}, // 375ed: cmp dword ptr [ebp*4 + 0x586af4], 0
  {0x3760b,0x00586c74}, // 37608: cmp dword ptr [ebp*4 + 0x586c74], 0
  {0x37626,0x00586be4}, // 37623: cmp dword ptr [ebp*4 + 0x586be4], 0
  {0x37641,0x00586ca4}, // 3763e: cmp dword ptr [ebp*4 + 0x586ca4], 0
  {0x3765c,0x00586d04}, // 37659: cmp dword ptr [ebp*4 + 0x586d04], 0
  {0x37684,0x00586884}, // 37681: cmp dword ptr [ebp*4 + 0x586884], 0
  {0x376a1,0x005867f4}, // 3769e: cmp dword ptr [ebp*4 + 0x5867f4], 0
  {0x376e0,0x00586674}, // 376dd: cmp dword ptr [ebp*4 + 0x586674], 0
  {0x376f4,0x00582354}, // 376f1: cmp dword ptr [eax*4 + 0x582354], 0
  {0x37702,0x00582384}, // 376ff: cmp dword ptr [eax*4 + 0x582384], 0
  {0x37724,0x005866a4}, // 37721: cmp dword ptr [ebp*4 + 0x5866a4], 0
  {0x37738,0x00582354}, // 37735: cmp dword ptr [eax*4 + 0x582354], 0
  {0x3775c,0x005866d4}, // 37759: cmp dword ptr [ebp*4 + 0x5866d4], 0
  {0x3777e,0x00586674}, // 3777b: cmp dword ptr [ebp*4 + 0x586674], 0
  {0x37792,0x00582354}, // 3778f: cmp dword ptr [eax*4 + 0x582354], 0
  {0x377a0,0x00582384}, // 3779d: cmp dword ptr [eax*4 + 0x582384], 0
  {0x377c5,0x005861c4}, // 377c2: cmp dword ptr [ebp*4 + 0x5861c4], 0
  {0x3780d,0x005863d4}, // 3780a: cmp dword ptr [ebp*4 + 0x5863d4], 0
  {0x37828,0x00586be4}, // 37825: cmp dword ptr [ebp*4 + 0x586be4], 0
  {0x378b1,0x005863d4}, // 378ae: cmp dword ptr [ebp*4 + 0x5863d4], 0
  {0x378c5,0x00584cf4}, // 378c2: cmp dword ptr [eax*4 + 0x584cf4], 0
  {0x378e7,0x005866a4}, // 378e4: cmp dword ptr [ebp*4 + 0x5866a4], 0
  {0x378fb,0x00582354}, // 378f8: cmp dword ptr [eax*4 + 0x582354], 0
  {0x37943,0x005862e4}, // 37940: cmp dword ptr [ebp*4 + 0x5862e4], 0
  {0x379a8,0x005864f4}, // 379a5: cmp dword ptr [ebp*4 + 0x5864f4], 0
  {0x379c5,0x0058f148}, // 379c3: cmp byte ptr [ebp + 0x58f148], 0
  {0x37a09,0x0058d2d4}, // 37a07: cmp byte ptr [ecx + 0x58d2d4], 0
  {0x37a2e,0x00586734}, // 37a2b: cmp dword ptr [ebp*4 + 0x586734], 0
  {0x37a53,0x005862b4}, // 37a50: cmp dword ptr [ebp*4 + 0x5862b4], 0
  {0x37a78,0x005864c4}, // 37a75: cmp dword ptr [ebp*4 + 0x5864c4], 0
  {0x37a9d,0x00586314}, // 37a9a: cmp dword ptr [ebp*4 + 0x586314], 0
  {0x37ac2,0x005861c4}, // 37abf: cmp dword ptr [ebp*4 + 0x5861c4], 0
  {0x37b8f,0x00586344}, // 37b8c: cmp dword ptr [ebp*4 + 0x586344], 0
  {0x37bb3,0x005866d4}, // 37bb0: cmp dword ptr [ebp*4 + 0x5866d4], 0
  {0x37bd0,0x005867c4}, // 37bcd: cmp dword ptr [ebp*4 + 0x5867c4], 0
  {0x37c0b,0x00586884}, // 37c08: cmp dword ptr [ebp*4 + 0x586884], 0
  {0x37c68,0x005866d4}, // 37c65: cmp dword ptr [ebp*4 + 0x5866d4], 0
  {0x37c8c,0x00586884}, // 37c89: cmp dword ptr [ebp*4 + 0x586884], 0
  {0x37cc9,0x005866d4}, // 37cc6: cmp dword ptr [ebp*4 + 0x5866d4], 0
  {0x37ce4,0x00586d34}, // 37ce1: cmp dword ptr [ebp*4 + 0x586d34], 0
  {0x37cf8,0x00584d84}, // 37cf5: cmp dword ptr [eax*4 + 0x584d84], 0
  {0x37d45,0x0058d2db}, // 37d43: cmp byte ptr [eax + 0x58d2db], 1
  {0x37d6c,0x00586d94}, // 37d69: cmp dword ptr [ebp*4 + 0x586d94], 0
  {0x37d89,0x00586dc4}, // 37d86: cmp dword ptr [ebp*4 + 0x586dc4], 0
  {0x37db3,0x00586bb4}, // 37db0: cmp dword ptr [ebp*4 + 0x586bb4], 0
  {0x37dd0,0x00586df4}, // 37dcd: cmp dword ptr [ebp*4 + 0x586df4], 0
  {0x37deb,0x00586af4}, // 37de8: cmp dword ptr [ebp*4 + 0x586af4], 0
  {0x37e06,0x00586ca4}, // 37e03: cmp dword ptr [ebp*4 + 0x586ca4], 0
  {0x37e21,0x00586ac4}, // 37e1e: cmp dword ptr [ebp*4 + 0x586ac4], 0
  {0x37e3c,0x00586d34}, // 37e39: cmp dword ptr [ebp*4 + 0x586d34], 0
  {0x37e6e,0x00586854}, // 37e6b: cmp dword ptr [ebp*4 + 0x586854], 0
  {0x37e82,0x00582264}, // 37e7f: cmp dword ptr [eax*4 + 0x582264], 0
  {0x37e9d,0x00586764}, // 37e9a: cmp dword ptr [ebp*4 + 0x586764], 0
  {0x37eb8,0x005867c4}, // 37eb5: cmp dword ptr [ebp*4 + 0x5867c4], 0
  {0x37ed3,0x00586794}, // 37ed0: cmp dword ptr [ebp*4 + 0x586794], 0
  {0x37eec,0x00586854}, // 37ee9: cmp dword ptr [ebp*4 + 0x586854], 0
  {0x37f00,0x00582264}, // 37efd: cmp dword ptr [eax*4 + 0x582264], 0
  {0x37f1d,0x00586cd4}, // 37f1a: cmp dword ptr [ebp*4 + 0x586cd4], 0
  {0x37f38,0x00586794}, // 37f35: cmp dword ptr [ebp*4 + 0x586794], 0
  {0x37f55,0x00586cd4}, // 37f52: cmp dword ptr [ebp*4 + 0x586cd4], 0
  {0x37fbe,0x00586ca4}, // 37fbb: cmp dword ptr [ebp*4 + 0x586ca4], 0
  {0x380e1,0x005864f4}, // 380de: cmp dword ptr [ebp*4 + 0x5864f4], 0
  {0x3817e,0x00586404}, // 3817b: cmp dword ptr [ebp*4 + 0x586404], 0
  {0x3823a,0x005863a4}, // 38237: cmp dword ptr [ebp*4 + 0x5863a4], 0
  {0x38286,0x005862e4}, // 38283: cmp dword ptr [ebp*4 + 0x5862e4], 0
  {0x382d2,0x005862e4}, // 382cf: cmp dword ptr [ebp*4 + 0x5862e4], 0
  {0x382ed,0x00586884}, // 382ea: cmp dword ptr [ebp*4 + 0x586884], 0
  {0x394e5,0xffa63358}, // 394e3: lea ebx, [ecx - 0x59cca8]
  {0x3966b,0xffa63358}, // 39669: lea eax, [ebx - 0x59cca8]
  {0x3a485,0x0057f0f0}, // 3a483: lea edi, [edx + 0x57f0f0]
  {0x3a4b5,0x0058f3e0}, // 3a4b1: movzx ebp, byte ptr [edi + esi*8 + 0x58f3e0]
  {0x3a4e8,0x0058d2b0}, // 3a4e4: movzx edi, byte ptr [edx + edi + 0x58d2b0]
  {0x3a591,0x005863a4}, // 3a58e: cmp dword ptr [esi*4 + 0x5863a4], 0
  {0x3a5de,0x005866d4}, // 3a5db: cmp dword ptr [esi*4 + 0x5866d4], 0
  {0x3a699,0x005866d4}, // 3a696: cmp dword ptr [esi*4 + 0x5866d4], 0
  {0x3a6e1,0x005863a4}, // 3a6de: cmp dword ptr [esi*4 + 0x5863a4], 0
  {0x3a724,0x00586d94}, // 3a721: cmp dword ptr [esi*4 + 0x586d94], 0
  {0x3a767,0x00586cd4}, // 3a764: cmp dword ptr [esi*4 + 0x586cd4], 0
  {0x3a98d,0x005864f4}, // 3a98a: cmp dword ptr [esi*4 + 0x5864f4], 0
  {0x3a9fb,0x005866d4}, // 3a9f8: cmp dword ptr [esi*4 + 0x5866d4], 0
  {0x3aacb,0x00586ca4}, // 3aac8: cmp dword ptr [esi*4 + 0x586ca4], 0
  {0x3ab79,0x0058f2fe}, // 3ab75: movzx edi, byte ptr [edx + edi + 0x58f2fe]
  {0x3ac18,0x005866a4}, // 3ac15: cmp dword ptr [esi*4 + 0x5866a4], 0
  {0x3ac2c,0x00582354}, // 3ac29: cmp dword ptr [eax*4 + 0x582354], 0
  {0x3ac5f,0x005866a4}, // 3ac5c: cmp dword ptr [esi*4 + 0x5866a4], 0
  {0x3ac73,0x00582354}, // 3ac70: cmp dword ptr [eax*4 + 0x582354], 0
  {0x3acfc,0x0058ce24}, // 3acf9: cmp byte ptr [edi + esi*8 + 0x58ce24], 0
  {0x3ad2d,0x0058cf4f}, // 3ad2b: cmp byte ptr [ebx + 0x58cf4f], 0
  {0x3ad59,0x0058cf4e}, // 3ad57: cmp byte ptr [ebx + 0x58cf4e], 0
  {0x3ad76,0x0058cf4d}, // 3ad74: cmp byte ptr [ebx + 0x58cf4d], 0
  {0x3ad93,0x0058cf4c}, // 3ad91: cmp byte ptr [ebx + 0x58cf4c], 0
  {0x3adb0,0x0058cf4b}, // 3adae: cmp byte ptr [ebx + 0x58cf4b], 0
  {0x3add8,0x0058cf49}, // 3add6: cmp byte ptr [ebx + 0x58cf49], 0
  {0x3ae09,0x0058cf47}, // 3ae07: cmp byte ptr [ebx + 0x58cf47], 0
  {0x3ae42,0x0058cf46}, // 3ae40: cmp byte ptr [ebx + 0x58cf46], 0
  {0x3ae51,0x0058cf45}, // 3ae4f: cmp byte ptr [ebx + 0x58cf45], 0
  {0x3ae60,0x0058cf44}, // 3ae5e: cmp byte ptr [ebx + 0x58cf44], 0
  {0x3ae88,0x0058f148}, // 3ae86: cmp byte ptr [ebx + 0x58f148], 0
  {0x3aea2,0x0058f147}, // 3aea0: cmp byte ptr [ebx + 0x58f147], 0
  {0x3aebf,0x0058f146}, // 3aebd: cmp byte ptr [ebx + 0x58f146], 0
  {0x3aef2,0x0058f143}, // 3aef0: cmp byte ptr [ebx + 0x58f143], 0
  {0x3aefe,0x0058f141}, // 3aefc: cmp byte ptr [ebx + 0x58f141], 0
  {0x3af1b,0x0058f140}, // 3af19: cmp byte ptr [ebx + 0x58f140], 0
  {0x3af32,0x0058cf5a}, // 3af30: cmp byte ptr [ebx + 0x58cf5a], 0
  {0x3af4f,0x0058cf59}, // 3af4d: cmp byte ptr [ebx + 0x58cf59], 0
  {0x3af5b,0x0058cf58}, // 3af59: cmp byte ptr [ebx + 0x58cf58], 0
  {0x3af78,0x0058cf57}, // 3af76: cmp byte ptr [ebx + 0x58cf57], 0
  {0x3af84,0x0058cf55}, // 3af82: cmp byte ptr [ebx + 0x58cf55], 0
  {0x3afad,0x0058cf54}, // 3afab: cmp byte ptr [ebx + 0x58cf54], 0
  {0x3afd6,0x0058cf53}, // 3afd4: cmp byte ptr [ebx + 0x58cf53], 0
  {0x3aff4,0x0058cf51}, // 3aff2: cmp byte ptr [ebx + 0x58cf51], 0
  {0x3b01a,0x0058f038}, // 3b017: cmp byte ptr [edi + esi*4 + 0x58f038], 0
  {0x3b090,0x0057f0f0}, // 3b08e: lea ebp, [edi + 0x57f0f0]
  {0x3b0cc,0x0058f230}, // 3b0c8: movzx edi, byte ptr [edi + ecx*2 + 0x58f230]
  {0x3b221,0x005866a4}, // 3b21e: cmp dword ptr [edx*4 + 0x5866a4], 0
  {0x3b235,0x00584e14}, // 3b232: cmp dword ptr [ebx*4 + 0x584e14], 0
  {0x3b517,0x006d1260}, // 3b516: mov eax, dword ptr [0x6d1260]
  {0x3b5bd,0x006d1260}, // 3b5bc: mov eax, dword ptr [0x6d1260]
  {0x3b649,0x00628430}, // 3b647: mov edi, dword ptr [0x628430]
  {0x3bda7,0x00585084}, // 3bda4: cmp dword ptr [eax*4 + 0x585084], 0
  {0x3c169,0x0059cd4d}, // 3c166: movzx esi, byte ptr [eax + 0x59cd4d]
  {0x3c16e,0x0059cca8}, // 3c16d: add eax, 0x59cca8
  {0x4f885,0xffa63358}, // 4f883: lea ebp, [ebx - 0x59cca8]
};
