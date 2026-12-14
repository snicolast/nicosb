# SpeedBusters.exe: what the recompiler has to handle

GOG build (MSVC 6.0, 1999-10-05). Function starts from Ghidra 12.2's analysis
(`python tools/decompile.py -t SpeedBusters.exe --all`), counted by
`python tools/exe_inventory.py` with capstone over each function's bytes, from its
start to the next function's (padding included). Measured 2026-11-29.

| | |
|---|---|
| functions | 2,445 |
| code | 727,034 bytes, 240,796 instructions (of them 19,000 `nop` and 285 `int3`: padding between functions) |
| direct calls | 10,033 |
| calls into the imports (kernel32, user32, ...) | 728 |
| calls through a pointer in `.data`/`.rdata` (the plug-ins' entry points, function tables) | 789, and 52 jumps |
| calls through a register (C++ virtual calls, callbacks) | 784 |
| calls through other memory operands | 217, and 6 jumps |
| jump tables (`jmp [reg*4+table]`, switch statements) | 110 |
| x87 floating point | 3,456 instructions, in 184 functions only |
| `rep movs`/`stos` (memcpy/memset inlined by MSVC) | 1,686 |
| `adc`/`sbb`/`setcc` (flags read as values) | 615; `pushfd`/`popfd`/`lahf`/`sahf` 30 |
| MMX/SSE | 3 (a CPU check), `cpuid` 1, `rdtsc` 2, `in`/`out` 9 |

What it says for the translator:

- **The game is mostly integer.** Only 184 functions touch the x87, and `shrd`
  (1,090), `sar` and `imul` are frequent: the CPA engine works in fixed point.
  The x87 translation can start narrow and grow with the functions that need it.
- **Indirect control flow is modest and typed**: 110 switch tables Ghidra already
  resolved, ~800 calls through registers (virtual calls, callbacks such as the
  ones `_Affichage3D@28` receives), ~800 through fixed pointers (the plug-in
  entry points the game fills with `GetProcAddress`). All of them go through one
  table from guest address to translated function.
- **728 calls into Windows**: the list of imports the port has to provide
  (USER32 48, KERNEL32 119 names, DINPUT 1, WINMM 2, ...; `tools/peinfo.py`).
- **Flags as values** (615) and saved flags (30) are rare enough to translate
  exactly where they appear; elsewhere flags are only compared.
- `in`/`out`, `rdtsc`, `cpuid`, the MMX check: a handful, to replace by hand
  (probably the C runtime's CPU detection and a timer).

The largest functions (bytes): 0x4300f0 (7,920), 0x43f980 (7,120), 0x446dd0
(6,848), 0x43d5c0 (6,272), 0x4a5d30 (6,080). The full per-function counts are in
`out/exe_inventory.json`.
