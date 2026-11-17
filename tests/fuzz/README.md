# Fuzz Test Harnesses

Coverage-guided fuzz testing, targeting [AFL++](https://github.com/AFLplusplus/AFLplusplus). The harnesses use the
`LLVMFuzzerTestOneInput` interface so they also run unmodified under [libFuzzer](https://llvm.org/docs/LibFuzzer.html)
and are compatible with [OSS-Fuzz](https://github.com/google/oss-fuzz).

---

## Prerequisites

### Ubuntu / Debian

Install all required dependencies in one step:

```bash
sudo apt-get update
sudo apt-get install -y \
    afl++ \
    clang \
    llvm \
    llvm-dev \
    python3 \
    cmake \
    ninja-build
```

`afl++` pulls in `afl-clang-fast++`, `afl-fuzz`, `afl-cmin`, `afl-tmin`, `afl-whatsup`, and `afl-plot`. `llvm` /
`llvm-dev` provide `llvm-symbolizer`, which is needed to resolve symbol names in ASAN crash reports.

> **Version note:** The `afl++` package in Ubuntu 26.04 LTS ships AFL++ 4.33c. If you need a newer release, see the
> [AFL++ installation instructions](https://github.com/AFLplusplus/AFLplusplus/blob/stable/docs/INSTALL.md).

### Verify the installation

```bash
afl-fuzz --version
afl-clang-fast++ --version
llvm-symbolizer --version
```

---

## Building

The fuzz targets are gated behind the `ENABLE_FUZZTESTS` CMake option, which is **off by default** to avoid affecting
normal builds.

### Recommended configuration (AFL++ + AddressSanitizer)

```bash
mkdir build_fuzz && cd build_fuzz

CXX=afl-clang-fast++ CC=afl-clang-fast \
cmake .. \
    -DCMAKE_BUILD_TYPE=Debug \
    -DENABLE_FUZZTESTS=ON \
    -DENABLE_ASAN=ON \
    -DBUILD_TESTING=OFF \
    -DENABLE_DPDK=OFF

make -j$(nproc) fuzz_targets
```

`fuzz_targets` is an aggregate target that builds every fuzz binary and generates their seed corpus, so no target list
needs updating when a new harness is added.

`ENABLE_ASAN=ON` adds `-fsanitize=address` on top of the fuzzer instrumentation, which is the recommended combination
for catching memory safety bugs.

> **Note:** `BUILD_TESTING=OFF` is optional but speeds up the build by skipping the full unit-test suite. The fuzz
> targets have no dependency on it.

### libFuzzer (alternative, no AFL++ required)

The same source files compile directly with libFuzzer if you do not have AFL++ installed. Replace the compiler wrappers
with plain `clang++`:

```bash
mkdir build_libfuzz && cd build_libfuzz

CXX=clang++ CC=clang \
cmake .. \
    -DCMAKE_BUILD_TYPE=Debug \
    -DENABLE_FUZZTESTS=ON \
    -DENABLE_ASAN=ON \
    -DBUILD_TESTING=OFF

make -j$(nproc) fuzz_targets
```

With a compiler other than the AFL++ wrappers and outside OSS-Fuzz, `ENABLE_FUZZTESTS` compiles every source with
`-fsanitize=fuzzer-no-link`, so that libFuzzer gets coverage feedback from the libraries under test and not only from
the harness sources.

### Restricting the instrumentation (optional)

By default every source of the build is instrumented, including the support libraries and the external dependencies that
a harness links. Restricting the instrumentation to the layer under test keeps the coverage map small, which makes each
new edge stand out to the fuzzer. List the sources to instrument in an allowlist. Use a separate build directory per
allowlist, as the other harnesses of the build then get no feedback from their own layers.

For AFL++, pass the allowlist with `AFL_LLVM_ALLOWLIST=/path/to/allowlist.txt` in the environment of the build. A
function is instrumented when either its source file or its name matches an entry, so list only the source files:

```text
src:*/lib/ofh/*
```

For libFuzzer, pass it with `-DCMAKE_C_FLAGS=-fsanitize-coverage-allowlist=/path/to/allowlist.txt` and the same
`CMAKE_CXX_FLAGS`. Clang reads the format of the sanitizer special case lists, in which a function is instrumented only
when both a `src:` and a `fun:` entry match, so the list also needs a `fun:` entry matching every function:

```text
src:*/lib/ofh/*
fun:*
```

---

## Seed corpus

> All commands from this point on are run from the **build directory**, so that the corpus, the findings and any other
> output stay out of the source tree. Paths starting with `../` refer to the source tree, assuming the build directory
> is created in the repository root as above.

The seeds of each layer are defined in the `seeds.py` next to its harnesses, as a `CORPORA` dict mapping each fuzz
target to its corpus sub-directory and seeds. A single tool, `tests/fuzz/gen_corpus.py`, writes them to disk.

The build generates the seed corpus into the build tree, one sub-directory per target under `tests/fuzz/corpus/`, with
the `fuzz_corpus` target, which `fuzz_targets` depends on:

```bash
make fuzz_corpus
```

Each layer registers its seeds with `add_fuzz_corpus()` in its `CMakeLists.txt`, so a new layer only needs a `seeds.py`
and that one line. The tool can also be run directly, for one or more layers, writing to any directory:

```bash
python3 ../tests/fuzz/gen_corpus.py ../tests/fuzz/*/seeds.py --out-dir tests/fuzz/corpus
```

### OSS-Fuzz zip format

With `--zip-dir`, the tool writes the seeds of each target as a zip file following the `$OUT/<target>_seed_corpus.zip`
convention expected by OSS-Fuzz. The OSS-Fuzz `build.sh` runs it from the repository root:

```bash
python3 tests/fuzz/gen_corpus.py tests/fuzz/*/seeds.py --zip-dir $OUT
```

---

## Running

### Prepare output directories

```bash
# Default: findings/ inside the build directory
mkdir -p findings/{mac_ul,ofh_rx,ngap,ngap_cu_cp,rrc_ue,rrc_cu_cp,gtpu,e1ap,f1ap}

# Alternative: any absolute path
export FUZZ_OUTPUT_DIR=/tmp/fuzz_findings
mkdir -p $FUZZ_OUTPUT_DIR/mac_ul $FUZZ_OUTPUT_DIR/ofh_rx $FUZZ_OUTPUT_DIR/ngap \
         $FUZZ_OUTPUT_DIR/ngap_cu_cp $FUZZ_OUTPUT_DIR/rrc_ue $FUZZ_OUTPUT_DIR/rrc_cu_cp \
         $FUZZ_OUTPUT_DIR/gtpu $FUZZ_OUTPUT_DIR/e1ap $FUZZ_OUTPUT_DIR/f1ap
```

`FUZZ_OUTPUT_DIR` is picked up automatically by `run_fuzzers.sh`. For manual `afl-fuzz` invocations, pass the path
directly via `-o`.

### MAC UL processor fuzzer

```bash
afl-fuzz \
    -i tests/fuzz/corpus/mac_ul \
    -o findings/mac_ul \
    -- ./tests/fuzz/mac/mac_ul_processor_fuzzer @@
```

This harness drives a `mac_ul_processor` the way the PHY does, with one Rx data indication per input. The MAC UL is
reached by any UE that has completed random access, before any RRC or NAS security, so the UL-SCH PDU is entirely
attacker-controlled.

Unpacking the UL-SCH PDU does not read the MAC CE payloads. `pdu_rx_handler` decodes them while dispatching each subPDU:
for the attached UE, for a Msg3 (the Buffer Status Report check and the MAC CEs deferred until the UE exists), and when
formatting the PDU for the log. The harness goes through `pdu_rx_handler` rather than the decoders alone, so that the
decoders run on exactly those paths.

#### Input format of the MAC UL processor fuzzer

The first byte is a control byte; the remaining bytes are the MAC UL-SCH PDU.

| Bit | Meaning                                                                                                                  |
| --- | ------------------------------------------------------------------------------------------------------------------------ |
| 0   | RNTI: 0 = C-RNTI of the attached UE, 1 = TC-RNTI without a UE context (Msg3)                                             |
| 1   | Receive the PDU as a MsgA PUSCH of a 2-step RACH, with a RA preamble index                                               |
| 2   | After a Msg3 with a UL-CCCH SDU, create the UE and hand its UL-CCCH SDU and deferred MAC CEs back to MAC, as the DU does |
| 3   | Before the reception, remove the DRB of the attached UE, as a UE reconfiguration does                                    |
| 4   | Before the reception, notify MAC that the attached UE applied its new configuration                                      |
| 5   | Remove the attached UE while the PDU is being processed                                                                  |
| 6   | The scheduler finds no TC-RNTI for the RA preamble of a MsgA                                                             |
| 7   | Unused                                                                                                                   |

The attached UE has C-RNTI `0x4601`, the C-RNTI of the C-RNTI MAC CE seeds, and SRB0, SRB1, SRB2 and one DRB (LCID 4).
The MAC UL is rebuilt for every input, so a crash reproduces from its input file alone. The MAC PDU can be empty, as a
PDU the PHY failed to fill.

Bits 3 and 4 reach the demultiplexing of SDUs for a removed logical channel, which MAC logs differently while the UE has
not yet applied its new configuration. Bit 5 runs the processing of the PDU, including the continuation of a C-RNTI MAC
CE, after the removal of the UE was requested. The harness writes every PDU to a PCAP that discards it, so that the PCAP
context is filled.

Logs are routed to `/dev/null` at debug level rather than switched off, because the subPDU formatter decodes the MAC CEs
it prints, which makes it part of the surface under test.

### OFH receiver fuzzer

```bash
afl-fuzz \
    -i tests/fuzz/corpus/ofh_rx \
    -o findings/ofh_rx \
    -- ./tests/fuzz/ofh/ofh_receiver_fuzzer @@
```

The receiver runs every received frame through the VLAN Ethernet, eCPRI and U-Plane decoders, so this one harness covers
all of them, under each decoder variant that the configuration selects. A decoder alone stops once a message is decoded,
and every value that fits in a field decodes. Whether a decoded symbol, PRB range or eAxC may be used depends on the
contexts that the PHY has requested and on the configuration, which is where the receiver indexes its buffers. This
harness wires the receiver and the uplink request handler of a sector to shared context repositories, as
`create_ofh_sector()` does, and replays an input made of uplink requests, received Ethernet frames and OTA symbols on a
single thread. Only the Ethernet receiver, the executors and the PHY-facing notifier are replaced.

The downlink side of the transmitter is not built: its Ethernet frame pools take most of the time to build a sector, and
none of it is reachable from received frames. The uplink C-Plane frame pool and the PHY buffers are built once and
reused, emptied, by every input. Everything else is rebuilt for every input, so a crash reproduces from its input file
alone.

The PHY-facing notifier aborts when the receiver notifies an uplink symbol or a PRACH window for a slot that was never
requested. Set `OFH_FUZZ_DEBUG_LOG` to print the OFH logs to stdout when replaying an input, which is the quickest way
to see how far an input gets.

#### Input format of the OFH receiver fuzzer

The first four bytes configure the sector. Then follows a sequence of operations, each one byte whose three low bits
select the operation, followed by its arguments. At most 256 operations are replayed, and once they are done the OTA
time advances until every reception window has closed.

| Byte | Bits | Meaning                                                                                |
| ---- | ---- | -------------------------------------------------------------------------------------- |
| 0    | 0    | PRACH C-Plane enabled                                                                  |
| 0    | 1    | Ignore the start symbol of PRACH U-Plane messages                                      |
| 0    | 2    | Ignore the eCPRI payload size field                                                    |
| 0    | 3    | Ignore the eCPRI sequence identifier field                                             |
| 0    | 4    | Metrics enabled                                                                        |
| 0    | 5    | Dynamic uplink compression header, instead of the static one                           |
| 0    | 6    | 30 kHz subcarrier spacing, instead of 15 kHz                                           |
| 0    | 7    | RU operating bandwidth of 50 MHz at 15 kHz or 100 MHz at 30 kHz, not the cell one      |
| 1    | 0-7  | Uplink compression: bit 7 selects BFP, bits 0-3 the bit width (from 2 to 16, or BFP's) |
| 2    | 0-7  | PRACH compression, as byte 1                                                           |
| 3    | 0-1  | Number of antennas minus one                                                           |
| 3    | 2-3  | Cell bandwidth: 5, 10, 20 or 40 MHz                                                    |
| 3    | 4    | O-RAN FS_Offset configured, with the value of bits 5-7                                 |

| Op  | Arguments                                                                            | Effect                                                                   |
| --- | ------------------------------------------------------------------------------------ | ------------------------------------------------------------------------ |
| 0   | slot delta                                                                           | Uplink request for the OTA slot plus the delta, with a resource grid     |
| 1   | slot delta, format, start symbol, RB offset, TD occasions                            | PRACH request with a PRACH buffer, the arguments reduced to valid values |
| 2   | eAxC, flags, [SEQ_ID], [eCPRI size, 2 bytes], [eCPRI header, 2 bytes], length, bytes | U-Plane message wrapped in valid Ethernet and eCPRI headers              |
| 3   | length (2 bytes), bytes                                                              | Ethernet frame received as is                                            |
| 4   | number of symbols minus one                                                          | OTA time advanced symbol by symbol                                       |

The slot delta is reduced modulo the processing delay of two slots plus two, so that a request can come one slot too
early and reuse a repository entry. A request becomes visible to the receiver at the next OTA symbol, as in the DU.

The eAxC byte of a U-Plane message selects, with bit 7 clear, a configured uplink eAxC and then a PRACH eAxC, and with
bit 7 set, the eAxC value of bits 0-6. The flags are:

| Bit | Meaning                                                                                                                    |
| --- | -------------------------------------------------------------------------------------------------------------------------- |
| 0-1 | Slot written into the message header: 0 = as in the message, 1 = last uplink request, 2 = last PRACH request, 3 = OTA slot |
| 2   | Sequence identifier generated by the harness, in order for each eAxC. Otherwise it is read from the input                  |
| 3   | eCPRI payload size read from the input. Otherwise it is set from the message length                                        |
| 4   | First two bytes of the eCPRI header (revision, C bit and message type) read from the input. Otherwise 0x10 0x00            |

### NGAP PDU decoder fuzzer (ASN.1 only)

```bash
afl-fuzz \
    -i tests/fuzz/corpus/ngap \
    -o findings/ngap \
    -- ./tests/fuzz/ngap/ngap_pdu_decoder_fuzzer @@
```

### NGAP full-stack CU-CP fuzzer

```bash
# Recommended: AFL_FAST_CAL for higher throughput (the CU-CP stays alive across iterations)
AFL_FAST_CAL=1 afl-fuzz \
    -i tests/fuzz/corpus/ngap_cu_cp \
    -o findings/ngap_cu_cp \
    -- ./tests/fuzz/ngap/ngap_cu_cp_fuzzer @@
```

> **Note:** Use `AFL_FAST_CAL=1` (persistent mode) or libFuzzer for throughput; in standard fork mode each child re-runs
> the NG Setup handshake before processing its input.

Spins up a real CU-CP with stub AMF, CU-UP and DU peers attached and injects decoded NGAP messages into it, so that the
validators, procedure dispatcher and state machines all run.

A UE is brought up before each input, and the message is pointed at it by a rewrite of the AMF-UE-NGAP-ID and the
RAN-UE-NGAP-ID that the message carries. Both halves are necessary: most of NGAP is UE-associated, so without a UE, or
with one that the message does not name, the CU-CP rejects each input at the UE lookup before a procedure runs. Only
initiating messages are rewritten, because that is the direction the AMF sends.

#### Input format

The first byte is a control byte. The rest is a chain of length-prefixed messages: one length byte, then that number of
bytes of NGAP PDU. A short final message ends the chain, so that a mutation that shortens the input removes one message
and does not make the remainder invalid. The harness takes at most 16 messages from one input.

One input carries a chain and not a single PDU, because use-after-free and state confusion occur in the orderings
between procedures. A context that a handover re-keys while a release runs is only reachable if you drive the sequence
that gets there, and a single malformed message cannot do that.

| Bit | Meaning                                           |
| --- | ------------------------------------------------- |
| 0-1 | UE state reached before the messages are injected |
| 2-7 | Unused                                            |

| Value | UE state                                                                      |
| ----- | ----------------------------------------------------------------------------- |
| 0     | UE created by an Initial UL RRC Message Transfer, awaiting `RRCSetupComplete` |
| 1     | `RRCSetupComplete` handled. SRB1 is up, AS security is not active             |
| 2     | AS security activated on SRB1, UE capabilities transferred, SRB2 created      |
| 3     | As 2, plus a PDU session setup that awaits the `RRCReconfigurationComplete`   |

As with the RRC harness, the bring-up is checked once at startup and the harness aborts if it did not complete, so that
a UE that silently fails to come up cannot look like a healthy run.

### RRC UE uplink fuzzer

```bash
AFL_FAST_CAL=1 afl-fuzz \
    -i tests/fuzz/corpus/rrc_ue \
    -o findings/rrc_ue \
    -- ./tests/fuzz/rrc/rrc_ue_fuzzer @@
```

This harness drives an `rrc_ue_impl` directly, with no CU-CP, PDCP or F1AP around it. RRC is the only CU-CP layer an
unauthenticated attacker reaches: `RRCSetupRequest`, `RRCSetupComplete` and `RRCReestablishmentRequest` are processed
before AS security is activated.

Injecting above PDCP is what makes the layer fuzzable at all. Once security is activated, PDCP verifies a MAC-I over the
RRC PDU, so a mutated payload is rejected before RRC ever sees it and the UE is released. Above PDCP the
`integrity_verified` flag becomes a fuzzer-controlled input bit, which is what reaches the TS 38.331 Annex B1 gating
branches in `rrc_ue_impl::handle_pdu()`: a protected message arriving unprotected, and an unprotected message arriving
protected.

#### Input format of the RRC UE uplink fuzzer

The first byte is a control byte; the remaining bytes are the RRC PDU.

| Bit | Meaning                                                     |
| --- | ----------------------------------------------------------- |
| 0   | Logical channel: 0 = UL-CCCH, 1 = UL-DCCH                   |
| 1   | `integrity_verified` flag passed to the UL-DCCH handler     |
| 2   | SRB: 0 = SRB1, 1 = SRB2                                     |
| 3-4 | UE state reached before the payload is injected (see below) |
| 5-7 | Unused                                                      |

| Value | UE state                                                                |
| ----- | ----------------------------------------------------------------------- |
| 0     | Fresh. No RRC connection; only UL-CCCH is meaningful                    |
| 1     | `RRCSetupRequest` handled, `RRCSetup` sent, awaiting `RRCSetupComplete` |
| 2     | `RRCSetupComplete` handled. SRB1 is up, AS security is not active       |
| 3     | AS security activated on SRB1 and SRB2 created                          |

The UE is rebuilt for every input, so a crash reproduces from its input file alone rather than depending on the inputs
the fuzzer happened to run before it. The canned messages used to reach each state come from
`tests/unittests/rrc/rrc_ue_test_helpers.h`.

Logs are routed to `/dev/null` at debug level rather than switched off: `log_rrc_message()` and the `to_json()` call in
`rrc_ue_impl::store_ue_capabilities()` walk the decoded, attacker-controlled ASN.1 structures, which makes them part of
the surface under test.

### Full-stack RRC / CU-CP fuzzer

```bash
AFL_FAST_CAL=1 afl-fuzz \
    -i tests/fuzz/corpus/rrc_cu_cp \
    -o findings/rrc_cu_cp \
    -- ./tests/fuzz/rrc/rrc_cu_cp_fuzzer @@
```

Injects RRC messages through a complete CU-CP with stub AMF, CU-UP and DU peers attached, so that the F1AP, PDCP and
CU-CP layers around RRC are exercised on every input. The F1AP wrapper and the PDCP PDU are scaffolding the harness
builds; only the RRC messages inside are mutated. Fuzzing the F1AP wrapper itself belongs in a target under
`tests/fuzz/f1ap`.

A UE is created and released for every input, so a crash reproduces from its input file alone. The UE pool is capped at
8, which turns a UE that fails to be released into an immediate failure to create the next one rather than a slow leak.
The stub DU and AMF therefore complete every UE Context Release, including those the CU-CP starts of its own accord on a
message it rejects, and the harness advances the clock until the CU-CP has released the UE, when a procedure in progress
holds the release back until its guard timer expires. A UE left behind would make every later input fail at admission,
and the coverage of a corpus replay would then depend on the order of the inputs.

#### Input format of the full-stack fuzzer

The first byte is a control byte; the remaining bytes are a sequence of steps. It carries no `integrity_verified` bit,
unlike `rrc_ue_fuzzer`: here PDCP derives that from the MAC-I the harness computes.

| Bit | Meaning                                           |
| --- | ------------------------------------------------- |
| 0-1 | UE state reached before the steps run (see below) |
| 2-7 | Unused                                            |

| Value | UE state                                                                      |
| ----- | ----------------------------------------------------------------------------- |
| 0     | UE created by an Initial UL RRC Message Transfer, awaiting `RRCSetupComplete` |
| 1     | `RRCSetupComplete` handled. SRB1 is up, AS security is not active             |
| 2     | AS security activated on SRB1, UE capabilities transferred, SRB2 created      |
| 3     | As 2, plus a PDU session setup that awaits the `RRCReconfigurationComplete`   |

Each step is a type byte, a length byte and that many bytes of payload. The type is taken modulo 13, so that every byte
value names a step. A truncated final step ends the sequence, so that a mutation that shortens the input drops one step
and does not make the remainder invalid. The harness takes at most 16 steps from one input.

| Type | Step                                                                                                       |
| ---- | ---------------------------------------------------------------------------------------------------------- |
| 0    | UL-CCCH message, the payload, from a new UE                                                                |
| 1    | UL-DCCH message on SRB1, the payload                                                                       |
| 2    | UL-DCCH message on SRB2, the payload                                                                       |
| 3    | Advance the clock by (first payload byte + 1) x 16 ms, 16 ms without a payload                             |
| 4    | Initial Context Setup from the AMF, up to the `SecurityModeCommand`, with the DU-side PDCP keyed           |
| 5    | PDU Session Resource Setup of PDU session 1 from the AMF, up to the `RRCReconfiguration` that adds its DRB |
| 6    | PDU Session Resource Modify of PDU session 1 from the AMF                                                  |
| 7    | PDU Session Resource Release of PDU session 1 from the AMF                                                 |
| 8    | Downlink NAS Transport from the AMF, which the CU-CP forwards in a `DLInformationTransfer`                 |
| 9    | UE Context Modification from the AMF                                                                       |
| 10   | UE Context Release from the AMF                                                                            |
| 11   | UE Context Release Request from the DU, as on a radio link failure, completed when the input ends          |
| 12   | UL-DCCH message on SRB1, the payload, without integrity protection, as a `SecurityModeFailure` is sent     |

Only the RRC messages of steps 0 to 2 and 12 are mutated; the other steps are messages the harness builds, which start a
procedure that the messages after them then answer. Most UL-DCCH messages are only handled while a procedure waits for
them: a `UECapabilityInformation`, for example, only reaches the capability decoding after the `UECapabilityEnquiry` of
step 4, and a `RRCReconfigurationComplete` only completes something after step 5, 6 or 7. A single message per input
cannot express that, and neither can the bring-up states alone.

The RRC transaction IDs the CU-CP uses are deterministic per UE, so the seeds answer each procedure with the ID it
expects; see `tests/fuzz/rrc/seeds.py`.

#### Reaching the post-security states

Once AS security is active, the CU-CP's SRB entity verifies a MAC-I over every RRC PDU. A payload carrying a zero MAC
would be dropped on integrity failure and the UE released, so the fuzzer would never reach RRC at all.

The DU side therefore runs its own PDCP TX entities, keyed with the AS keys the CU-CP derives for the UE: the harness
rebuilds the security context from the K_gNB that the injected Initial Context Setup Request carries, using the same
algorithm preferences as the CU-CP configuration. Mutated payloads are then packed the way the UE packs them, MAC-I
included, and the CU-CP accepts them. Step 12 sends a message with a zero MAC-I instead, as a UE sends its
`SecurityModeFailure`: the CU-CP accepts it unprotected only while the `SecurityModeCommand` is pending.

A wrong key, direction or algorithm would fail silently: every input dropped, the harness still reporting healthy
throughput while covering nothing past RRC Setup. To make that impossible to miss, the harness brings one UE all the way
up at startup and aborts if security did not activate.

#### Reaching the PDU session state

The stub CU-UP answers every Bearer Context Setup, Modification and Release, and the stub DU answers every UE Context
Modification Request, so procedures that wait on those peers run to their end instead of stalling. This applies to every
input of both CU-CP harnesses, whichever message started the procedure.

State 3 uses this to run a PDU Session Resource Setup for PDU session 1 up to the `RRCReconfiguration` that adds its
DRB. The input then answers that `RRCReconfiguration`, which the CU-CP sends with transaction ID 3, so a matching
`RRCReconfigurationComplete` completes the setup, and the release of the UE afterwards also tears down its bearers. The
startup check covers this state too.

#### Reaching mobility

The CU-CP is configured with measurements, as in a deployment with neighbours: the stub DU serves two cells, PCI 0 where
UEs are created and PCI 2, and a cell of another gNB, PCI 3, is configured as a neighbour of the first. The
`RRCReconfiguration` of a PDU session carries the measurement configuration, with a periodic report and an A3 event, so
a `MeasurementReport` naming a neighbour then triggers a handover:

- To the other cell of the DU, an intra-CU handover. The stub DU accepts the target UE, and from then on the harness
  sends as the UE does after the `RRCReconfiguration` with sync: on the target UE, with keys derived for the target cell
  and SRB PDCP entities that start over. A matching `RRCReconfigurationComplete` completes the handover, and a UE can be
  handed over any number of times within an input.
- To the cell of the other gNB, an inter-CU handover. The stub AMF answers the `HandoverRequired` with a
  `HandoverCommand`, and the CU-CP sends the UE the `RRCReconfiguration` it carries.

A handover the input never completes ends on the CU-CP's timers, and the harness releases the UEs it left in handovers
when the input ends. The seeds hold `MeasurementReport`s for each kind of handover; see `tests/fuzz/rrc/seeds.py`.

#### Choosing between the two RRC targets

|                                  | `rrc_ue_fuzzer` | `rrc_cu_cp_fuzzer`                         |
| -------------------------------- | --------------- | ------------------------------------------ |
| Layers under test                | RRC UE only     | F1AP, CU-CP, PDCP, RRC                     |
| `integrity_verified` as an input | Yes             | No, derived from the MAC-I                 |
| Throughput (ASan, Debug)         | ~1000 exec/s    | ~450 exec/s connected, ~110 exec/s secured |
| Cross-layer bugs                 | Out of reach    | In reach                                   |
| Procedure orderings              | Out of reach    | In reach, through the steps of an input    |

The secured state costs a full Initial Context Setup exchange per input, which is where the throughput difference
between the two states comes from.

### GTP-U PDU fuzzer

```bash
afl-fuzz \
    -i tests/fuzz/corpus/gtpu \
    -o findings/gtpu \
    -- ./tests/fuzz/gtpu/gtpu_pdu_fuzzer @@
```

Dissects one raw GTP-U PDU per input with the `gtpu_dissect_pdu()` function. The seeds are the test vectors of
`tests/unittests/gtpu/gtpu_test_shared.h`.

Remark: An input is a GTP-U PDU not only a G-PDU, thus the seeds also contain Echo Request, Echo Response and Error
Indication messages, which are not G-PDUs.

### E1AP PDU decoder fuzzer

```bash
afl-fuzz \
    -i tests/fuzz/corpus/e1ap \
    -o findings/e1ap \
    -- ./tests/fuzz/e1ap/e1ap_pdu_decoder_fuzzer @@
```

Decodes one raw E1AP PDU per input via `e1ap_asn1_packer::handle_packed_pdu()`, which forwards only successful decodes
to its message sink. The seeds are the `rx_msg` test vectors of `tests/unittests/asn1/asn1_e1ap_test.cpp`, one request
and one response, with no harness prefix.

### F1AP PDU decoder fuzzer

```bash
afl-fuzz \
    -i tests/fuzz/corpus/f1ap \
    -o findings/f1ap \
    -- ./tests/fuzz/f1ap/f1ap_pdu_decoder_fuzzer @@
```

Decodes one raw F1AP PDU per input via `f1ap_asn1_packer::handle_packed_pdu()`, which forwards only successful decodes
to its message sink. The seeds are the test vectors of `tests/unittests/asn1/asn1_f1ap_test.cpp` and
`tests/unittests/f1ap/du/f1ap_du_ue_context_setup_procedure_test.cpp`, with no harness prefix.

### Running in parallel (recommended)

AFL++ scales linearly with additional CPU cores. Use one main instance (`-M`) and one or more secondary instances (`-S`)
pointing at the same output directory:

```bash
# Terminal 1 - main instance
afl-fuzz -M main \
    -i tests/fuzz/corpus/ofh_rx \
    -o findings/ofh_rx \
    -- ./tests/fuzz/ofh/ofh_receiver_fuzzer @@

# Terminal 2 - secondary instance
afl-fuzz -S worker1 \
    -i tests/fuzz/corpus/ofh_rx \
    -o findings/ofh_rx \
    -- ./tests/fuzz/ofh/ofh_receiver_fuzzer @@
```

In parallel mode, AFL++ writes each instance's findings to a named subdirectory: `findings/ofh_rx/main/`,
`findings/ofh_rx/worker1/`, etc.

### Monitoring progress

```bash
# Live dashboard for a running instance
afl-whatsup findings/ofh_rx

# Plot data over time
afl-plot findings/ofh_rx/main plot_dir && open plot_dir/index.html
```

---

## Measuring coverage

The edge counts that AFL++ and libFuzzer report include every instrumented source, so they say little about how much of
the layer under test a corpus reaches. A source-based coverage report restricted to that layer does. It needs a separate
libFuzzer build with clang's coverage mapping, which replays a corpus without fuzzing it:

```bash
mkdir build_cov && cd build_cov

CXX=clang++ CC=clang \
cmake .. \
    -DCMAKE_BUILD_TYPE=Debug \
    -DENABLE_FUZZTESTS=ON \
    -DBUILD_TESTING=OFF \
    -DCMAKE_C_FLAGS="-fprofile-instr-generate -fcoverage-mapping" \
    -DCMAKE_CXX_FLAGS="-fprofile-instr-generate -fcoverage-mapping"

make -j$(nproc) ofh_receiver_fuzzer

# Replay the queue of a fuzzing run (or a seed corpus) once, writing the execution counts.
LLVM_PROFILE_FILE=ofh_rx.profraw ./tests/fuzz/ofh/ofh_receiver_fuzzer -runs=0 \
    ../build_fuzz/findings/ofh_rx/default/queue
llvm-profdata merge -sparse ofh_rx.profraw -o ofh_rx.profdata

# Summary per source file, restricted to the layer under test.
llvm-cov report ./tests/fuzz/ofh/ofh_receiver_fuzzer -instr-profile=ofh_rx.profdata ../lib/ofh

# Annotated sources, to see which branches the corpus misses.
llvm-cov show ./tests/fuzz/ofh/ofh_receiver_fuzzer -instr-profile=ofh_rx.profdata -format=html \
    -output-dir=coverage_ofh ../lib/ofh
```

`llvm-profdata` and `llvm-cov` come with the `llvm` package and must match the version of clang.

---

## Triaging crashes

### Locating crash files

Crash inputs are written to `findings/<target>/<instance>/crashes/`. The instance is `default` for single-instance runs,
including those of `run_fuzzers.sh`, and the name given with `-M` or `-S` for parallel runs (e.g.
`findings/ofh_rx/main/crashes/`). To reproduce a crash:

```bash
./tests/fuzz/ofh/ofh_receiver_fuzzer \
    findings/ofh_rx/default/crashes/id:000000,*
```

### Minimising a crash

Reduce a crashing input to its smallest reproducing form before filing a bug:

```bash
afl-tmin \
    -i findings/ofh_rx/default/crashes/id:000000,* \
    -o minimised_crash \
    -- ./tests/fuzz/ofh/ofh_receiver_fuzzer @@
```

### Symbolising ASAN output

ASAN prints a full stack trace when the crash is reproduced. Pipe through `llvm-symbolizer` if symbol names are missing:

```bash
ASAN_SYMBOLIZER_PATH=$(which llvm-symbolizer) \
    ./tests/fuzz/ofh/ofh_receiver_fuzzer \
    findings/ofh_rx/default/crashes/id:000000,*
```

### Converting a crash to a unit-test literal

`crash_to_hex.py` converts AFL++ crash/hang input files into formats that can be pasted directly into a C++ unit test:

```bash
# Print a C array literal for a single crash file
python3 ../tests/fuzz/crash_to_hex.py --format c \
    findings/ofh_rx/default/crashes/id:000000,*

# Convert all crashes in a directory at once
python3 ../tests/fuzz/crash_to_hex.py --format c \
    findings/ofh_rx/default/crashes/
```

Available formats: `hex` (default), `xxd` (annotated hex dump), `c` (C/C++ `uint8_t` array literal). Add the resulting
literal to the appropriate unit test under `tests/unittests/` to prevent regressions.

---

## Updating the corpus

After a long local run, merge the newly discovered inputs back into the seed corpus so future runs start with a richer
base:

```bash
# Merge and deduplicate queue entries into the seed corpus
afl-cmin \
    -i findings/ofh_rx/default/queue \
    -o tests/fuzz/corpus/ofh_rx \
    -- ./tests/fuzz/ofh/ofh_receiver_fuzzer @@
```

The corpus in the build tree is not tracked and `fuzz_corpus` rewrites the generated seeds whenever a `seeds.py`
changes, so inputs worth keeping permanently should be added to the `seeds.py` of their layer. In CI the corpus
accumulates automatically across weekly runs via AFL++ resume mode — see [Corpus accumulation](#corpus-accumulation)
below.

---

## Docker

The `Dockerfile` in `tests/fuzz/` defines a build-environment image containing only system dependencies (AFL++, Clang,
LLVM, cmake, and the mandatory project libraries). Fuzz targets are compiled at run time from the checked-out source, so
the image only needs to be rebuilt when its dependencies change — not on every code change.

### Building the image

```bash
docker build -f ../tests/fuzz/Dockerfile -t ocudu-fuzz-deps ..
```

Bump `FUZZ_IMAGE_VERSION` in `.gitlab-ci.yml` after pushing a new image so the CI jobs pick it up.

### Running locally

Mount the repository and a findings directory into the container, then build and run inside it:

```bash
docker run --rm --privileged \
    -v "$(realpath ..):/src" \
    -v "$(pwd)/findings:/findings" \
    -w /src \
    ocudu-fuzz-deps bash -c "
        cmake -S . -B /build -GNinja \
            -DCMAKE_C_COMPILER=afl-clang-fast \
            -DCMAKE_CXX_COMPILER=afl-clang-fast++ \
            -DCMAKE_BUILD_TYPE=Debug \
            -DENABLE_FUZZTESTS=ON \
            -DENABLE_ASAN=ON \
            -DBUILD_TESTING=OFF \
            -DENABLE_UHD=OFF \
            -DENABLE_ZEROMQ=OFF \
            -DENABLE_FFTW=OFF \
            -DENABLE_MKL=OFF \
            -DENABLE_FFTZ=OFF \
            -DENABLE_ARMPL=OFF \
            -DENABLE_DPDK=OFF \
            -DENABLE_LIBNUMA=OFF \
            -DENABLE_BACKWARD=OFF \
            -DENABLE_WERROR=OFF
        ninja -C /build fuzz_targets
        PATH=/build/tests/fuzz/mac:/build/tests/fuzz/ofh:/build/tests/fuzz/ngap:/build/tests/fuzz/rrc:/build/tests/fuzz/gtpu:/build/tests/fuzz/e1ap:/build/tests/fuzz/f1ap:\$PATH \
            FUZZ_OUTPUT_DIR=/findings \
            FUZZ_CORPUS_DIR=/build/tests/fuzz/corpus \
            tests/fuzz/run_fuzzers.sh
    "
```

`--privileged` allows setting `/proc/sys/kernel/core_pattern` for accurate crash detection.

### Output layout

After the run, `findings/` in the build directory contains:

```text
findings/
├── ofh_receiver_fuzzer.log         afl-fuzz stdout for this target
├── ngap_pdu_decoder_fuzzer.log
├── ngap_cu_cp_fuzzer.log
├── ofh_rx/                         AFL++ output directory
│   └── default/                    AFL++ instance directory
│       ├── crashes/                inputs that caused a crash
│       ├── hangs/                  inputs that caused a hang
│       ├── queue/                  all corpus entries found
│       └── fuzzer_stats            run statistics
├── ngap/
└── ngap_cu_cp/
```

---

### Corpus accumulation

`run_fuzzers.sh` detects a prior queue automatically: if `$FUZZ_OUTPUT_DIR/<target>/default/queue/` has entries when a
run starts, AFL++ resumes from it (`-i -`); otherwise it starts from the seed corpus (`-i <corpus>`). The GitLab CI
cache restores `findings/` at the start of each weekly job, so coverage accumulates across runs without any manual
intervention.

---

## OSS-Fuzz

The build is compatible with [OSS-Fuzz](https://github.com/google/oss-fuzz). When `$LIB_FUZZING_ENGINE` is set,
`tests/fuzz/CMakeLists.txt` uses it as the link target instead of `-fsanitize=fuzzer`, and leaves compile flags empty so
OSS-Fuzz's own instrumentation (injected via `$CXXFLAGS`) takes precedence. Seed corpus zips can be generated with the
`--zip-dir` flag described in [Seed corpus](#seed-corpus).
