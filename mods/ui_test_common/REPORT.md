# Standalone A7 III test modules

Target ILCE-7M3 firmware 4.04. All builds and checks were performed offline with one agent. No USB/PMCA commands, camera tests, flashing, sudo, commits or pushes were run.

## Artifacts

| Module | Bytes | SHA-256 | PRH1 slot |
|---|---:|---|---|
| [UiInvalTest.mod](../ui_inval_test/build/UiInvalTest.mod) | 2444 | `84cff90d646f02e30c2706845465b33199bfc90f628f380506d236a19bbab3c3` | 6 |
| [UiGateTest.mod](../ui_gate_test/build/UiGateTest.mod) | 2644 | `bed90bbbaf7ad6b40f95e3665eeeb6a4beba01a2e0ec2eed98fdb94a3e4eb969` | 6 |
| [KeyLogTest.mod](../keylog_test/build/KeyLogTest.mod) | 852 | `0a47659b2ae9fd0f028f876f0818ac7adaf40fe43f69f2b943a98c9e20b4a347` | none |

The pinned `libObj.so` SHA-256 is `1117453a969c9dedeb9bf6b006514fd9c2644a79085590a797189df109d64d23`. All module sizes are divisible by four. The build checks the firmware hash, object relocations and hook fingerprints. The linked images have no undefined runtime helpers.

The available Clang rejects `-mgeneral-regs-only` for this ARM target. The
build uses `-mfpu=none` as specified by the handoff, with Capstone checks for
VFP and NEON instructions in each linked function.

## Verification

Run from the workspace root

```sh
.venv/bin/python source/src/ui_test_common/verify_all.py
```

This command completed with exit 0. It runs the following checks in order.

```sh
.venv/bin/python -m pip check
for mod in ui_inval_test ui_gate_test keylog_test; do
  .venv/bin/python source/src/ui_test_common/build.py source/src/$mod/build.json
  .venv/bin/python source/src/ui_test_common/verify.py source/src/$mod/build.json
done
.venv/bin/python source/src/ui_gate_test/check_gate_capstone.py
.venv/bin/python source/src/keylog_test/check_static.py
.venv/bin/python -u source/src/ui_inval_test/test_ui_inval.py
.venv/bin/python -u source/src/ui_gate_test/test_gate_unicorn.py
.venv/bin/python -u source/src/keylog_test/test_keylog_unicorn.py
.venv/bin/python -m unittest discover -s tests -v
.venv/bin/python source/src/ui_test_common/check_pack.py
```

| Check | UiInvalTest | UiGateTest | KeyLogTest |
|---|---|---|---|
| ABI, relocations, SMOD/RLC1, size alignment | PASS | PASS | PASS |
| Capstone zero VFP/NEON | PASS, 731 instructions | PASS, 817 instructions | PASS, 248 instructions |
| Unicorn at delta 0 and +0x01000000 | PASS, probe behavior | PASS, simulated input and drawing | PASS, simulated pass-through and logging |
| Collector path registered | PASS | PASS | PASS |
| Isolated pack build and paired digest | PASS | PASS | PASS |

The invalidation test additionally checks all seven supplied 16-byte firmware windows. Its separate disassembly scan counts 777 instructions including literal data. Unicorn simulates firmware calls and Linux syscalls. On macOS it may require host access to the cache-line-size sysctl. Seven collector unit tests passed without USB access.

## Reference comparison and safety

The active reference source for Wall B1 RCV VTable Probe and Wall B1 Port6 Status Probe was compared with the new modules. The corresponding built modules in the reference pack match that pack's manifest. Their SHA-256 values are `5291592a12073d39448f094983a0fb00a998b96c3fc29e9e498710461948ac7e` and `d8c0dcdff5227a3301adab6db30238ce33002c0619c7c37ad783012a5263b04f`. These probes use RTOS trampolines and hardware-specific scratch ranges. Their addresses and scratch ranges were not reused in the userspace tests.

The reference userspace PRH1 implementation informed the cross-CPU cache flush and guarded publication. The UI modules check the postRender fingerprint, use slot 6, clear their owned slot on OFF and wait 20 ms. No new module writes flash, persistent camera settings or RTOS scratch memory. Both input hooks target `libObj.so + 0x883c7c`. The existing MenuTouchFull patch targets are distinct, but suppression of every physical touch and dial producer remains unverified.

The UI modules share slot 6 and cannot run together. UiGateTest and KeyLogTest also share the input hook. The baseline source pack has no matching hook targets for the new input hook. The isolated pack check adds only one test module at a time and checks hook overlap, tar contents and the paired libJit digest. It leaves both existing runtime packs unchanged.

## Limitations

**UiInvalTest does not implement the requested native Stage 3 bitmap or seven-function dirty chain.** The available sources do not establish the construction ABI and lifecycle. The probe requests the existing full redraw during ACTIVE and draws its bar during natural callbacks in IDLE. This can repaint a larger area and cannot force an idle callback. The [blocker note](../../research/handoffs/UiInvalTest_native_stage3.md) records the evidence needed.

UiGateTest defers MENU press until release or a later event establishes the hold duration. Physical key mappings, touch coverage, display bounds and 60 Hz pacing require camera evidence. The input readers use Linux `process_vm_readv` to avoid directly dereferencing invalid pointers. If unavailable or denied, input is passed through without logging or gating. Kernel support and permissions on the camera are unverified. OFF drains are bounded and hardware quiescence remains unverified.

## Logs and test order

Test KeyLogTest first, then UiGateTest and UiInvalTest separately. Keep other mods using the same slot or input hook disabled.

- KeyLogTest writes `/tmp_bt/mods/key_log.log`
- UiGateTest writes `/tmp_bt/mods/ui_gate_test.log`
- UiInvalTest writes `/tmp_bt/mods/ui_inval_test.log`

[fetch_mod_log.py](../../../fetch_mod_log.py) registers all three paths. Use `.venv/bin/python fetch_mod_log.py --list` for offline inspection. Live invocation enters camera service mode and is outside this offline verification.

## Pack outputs

The isolated check ran `build_custom_pack.py` successfully for each module and verified its temporary tar and paired digest. The modules are now staged in `source/components`, and persistent [standalone variants](../../experimental/standalone_tests/README.md) have also been built and verified. The existing runtime packs remain unchanged.

Each variant contains the eight source components and one test. The generated
tar and libJit SHA-256 values are listed below.

| Variant | MLV2.TAR | libJit.so |
|---|---|---|
| UiInvalTest | `05491ba48e4de94a6a2d6321a2dfc34dba8070809321bff70cf553b9c974b00b` | `9201b3ce802863d51264db9e46ac1105886b1baa361818729020326aa905b373` |
| UiGateTest | `9559159bcb905776c99bf68ea38006fe8d7bb205906233fcc88046c11c7779df` | `efa233bf9f9367ef68cc4817104cdb2eadb77cbbe2d48b9f366e27394446e545` |
| KeyLogTest | `9f9747afab3fb942f08271492edd440c5bce00a00cc3c01868b8003aef6a0200` | `c4bf94b05784d4957cf4e6a487eb8cb60111e50a370430d3f2e17b4011830fdc` |

| Existing file | SHA-256 |
|---|---|
| [source/MLV2.TAR](../../MLV2.TAR) | `128439d9861bddefee652d9cb51b3ff8e1d1d81ac9c9a83c304845e88fb9f6d8` |
| [source/libJit.so](../../libJit.so) | `9275ed7202451a3b9ebb2b87ce32d29f8b155293842b0642c16eb07fe7264f8d` |
| [pack/MLV2.TAR](../../../pack/MLV2.TAR) | `03abe2cbae3dd8e9b42f07ebbee8a16cd2c7261ccb65d3e59472d71e2d5a956b` |
| [pack/libJit.so](../../../pack/libJit.so) | `97950f59e0c17d021b99cce8b795a115cf3bf855b044dfad254ad3963def292e` |
