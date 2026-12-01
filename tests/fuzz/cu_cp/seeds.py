# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI
# Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

"""
Seed corpus of the full-stack CU-CP fuzz harness.

The RRC and NGAP messages come from the seeds of the RRC and NGAP harnesses,
which this file loads rather than repeating them. The XnAP messages are
defined here.

Written to disk by tests/fuzz/gen_corpus.py, see CORPORA at the end of this file.
"""

import importlib.util
import pathlib


def _load_layer_seeds(layer: str):
    """The seeds module of another layer, loaded from its file as gen_corpus.py does."""
    path = pathlib.Path(__file__).resolve().parent.parent / layer / "seeds.py"
    spec = importlib.util.spec_from_file_location(layer + "_seeds", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


_rrc = _load_layer_seeds("rrc")
_ngap = _load_layer_seeds("ngap")

RRC_SETUP_COMPLETE = _rrc.RRC_SETUP_COMPLETE
RRC_UL_INFORMATION_TRANSFER = _rrc.RRC_UL_INFORMATION_TRANSFER
RRC_MEASUREMENT_REPORT = _rrc.RRC_MEASUREMENT_REPORT
NGAP_SEEDS = _ngap.NGAP_SEEDS

# ---------------------------------------------------------------------------
# Input format
# ---------------------------------------------------------------------------
# The harness takes a control byte selecting the UE state, then a sequence of
# steps: a step type byte, a length byte and that many bytes of payload. See
# tests/fuzz/README.md for the input format.
# ---------------------------------------------------------------------------

CU_CP_AWAITING_SETUP_COMPLETE = 0
CU_CP_CONNECTED = 1
CU_CP_SECURED = 2
CU_CP_AWAITING_RECONFIGURATION_COMPLETE = 3

# Step types, in the order of step_type in cu_cp_fuzzer.cpp.
UL_CCCH = 0
UL_DCCH_SRB1 = 1
UL_DCCH_SRB2 = 2
ADVANCE_TIME = 3
INITIAL_CONTEXT_SETUP = 4
PDU_SESSION_SETUP = 5
PDU_SESSION_MODIFICATION = 6
PDU_SESSION_RELEASE = 7
DL_NAS_TRANSPORT = 8
UE_CONTEXT_MODIFICATION = 9
AMF_UE_CONTEXT_RELEASE = 10
DU_UE_CONTEXT_RELEASE = 11
UL_DCCH_SRB1_UNPROTECTED = 12
NGAP_PDU = 13
XNAP_PDU = 14
XN_HANDOVER_REQUEST_ACK = 15


def steps(state: int, *items: tuple) -> bytes:
    """Control byte followed by (step type, payload) steps, with the payload as bytes or as hex."""
    out = bytes([state])
    for step_type, pdu in items:
        payload = pdu if isinstance(pdu, bytes) else bytes.fromhex(pdu)
        assert len(payload) < 256, "a step payload must fit a single length byte"
        out += bytes([step_type, len(payload)]) + payload
    return out


# The CU-CP numbers the RRC transactions of a UE in the order it opens them, so
# every sequence below answers with the transaction ID the CU-CP expects:
# RRCSetup 0, SecurityModeCommand 1, UECapabilityEnquiry 2, then the
# RRCReconfiguration of the first PDU session 3, and the next one 0 again.
# The PDUs come from tests/test_doubles/rrc/rrc_test_messages.cpp, packed with
# pack_ul_dcch_msg(): create_security_mode_complete(1),
# create_ue_capability_info(2) and create_rrc_reconfiguration_complete(3) and (0).
SECURITY_MODE_COMPLETE = "2a00"
SECURITY_MODE_FAILURE = "3200"
UE_CAPABILITY_INFORMATION = (
    "4c82202378680ce811d1968097e360e1a80000b0498b8000c1f86800637f"
    "e002e0013141360000000a800163401801e81c790e7c000090200789a001"
    "c4d00000000713410400800809a5600000068081489004803804200c07c0"
    "1000000000000010000000091c004100000965940401000009659400148e"
    "20d800012003e0f000108080100202004008004010020a40a000"
)
RRC_RECONFIGURATION_COMPLETE_3 = "0e00"
RRC_RECONFIGURATION_COMPLETE_0 = "0800"

# MeasurementReports for the measurement configuration of tests/fuzz/cu_cp/cu_cp_fuzz_env.h, which
# the CU-CP numbers measId 1 for the periodic report and measId 2, 3 and 4 for the A3 event on the
# serving, the external cell and the Xn-C peer cell frequency. Each reports the serving cell at RSRP 50 and the
# neighbour at RSRP 70, both in the serving MO and in the neighbour list.
#
# A3 report from PCI 0 naming PCI 2, the other cell of the DU: an intra-CU handover.
MEAS_REPORT_A3_TO_PCI_2 = "00410204005192012918100948c0"
# A3 report from PCI 2 naming PCI 0: the handover back.
MEAS_REPORT_A3_TO_PCI_0 = "00410204025192002918100148c0"
# A3 report naming PCI 3, the cell of another gNB: an inter-CU handover over NGAP.
MEAS_REPORT_A3_TO_PCI_3 = "0042020400519201a918100d48c0"
# A3 report for measId 4, on the frequency of the cell of the Xn-C peer, naming PCI 4, that cell:
# an inter-CU handover over XnAP.
MEAS_REPORT_A3_TO_PCI_4 = "00430204005192022918101148c0"
# Periodic report naming PCI 2 above the handover offset.
MEAS_REPORT_PERIODIC_TO_PCI_2 = "00400204005192012918100948c0"
# A3 report for measId 7, which the CU-CP never configured.
MEAS_REPORT_UNKNOWN_MEAS_ID = "00460204005192012918100948c0"

# ---------------------------------------------------------------------------
# RRC seeds
# ---------------------------------------------------------------------------
RRC_CU_CP_SEEDS = {
    # RRCSetupRequest on UL-CCCH: the pre-authentication entry point.
    "ccch_setup_request": steps(CU_CP_AWAITING_SETUP_COMPLETE, (UL_CCCH, "1dec89d05766")),

    # Corrupted UL-CCCH message (triggers the unpack failure path).
    "ccch_invalid": steps(CU_CP_AWAITING_SETUP_COMPLETE, (UL_CCCH, "9dec89de5766")),

    # RRCResumeRequest on UL-CCCH, which the CU-CP routes by its resume identity.
    "ccch_resume_request": steps(CU_CP_AWAITING_SETUP_COMPLETE, (UL_CCCH, "20202066f020")),

    # RRCSetupComplete on SRB1 against a UE awaiting it.
    "dcch_setup_complete": steps(CU_CP_AWAITING_SETUP_COMPLETE, (UL_DCCH_SRB1, RRC_SETUP_COMPLETE)),

    # Truncated MeasurementReport against a connected UE, before security activation.
    "dcch_before_security": steps(CU_CP_CONNECTED, (UL_DCCH_SRB1, "0000")),

    # RRCReconfigurationComplete on SRB1 after security activation, with no reconfiguration open.
    "dcch_reconfig_complete": steps(CU_CP_SECURED, (UL_DCCH_SRB1, "0a00")),

    # UL-DCCH on SRB2, which only exists after security activation.
    "dcch_srb2": steps(CU_CP_SECURED, (UL_DCCH_SRB2, "0000")),

    # Truncated payload (triggers the early-exit path).
    "dcch_truncated": steps(CU_CP_SECURED, (UL_DCCH_SRB1, "2a")),

    # Corrupt / non-RRC payload (triggers the unpack failure path).
    "dcch_invalid": steps(CU_CP_SECURED, (UL_DCCH_SRB1, "deadbeef")),

    # ULInformationTransfer with a complete message body, against a connected UE.
    "dcch_ul_information_transfer": steps(CU_CP_CONNECTED, (UL_DCCH_SRB1, RRC_UL_INFORMATION_TRANSFER)),

    # MeasurementReport naming PCI 2 after security activation, which hands over a UE that has no
    # PDU session yet.
    "dcch_measurement_report": steps(CU_CP_SECURED, (UL_DCCH_SRB1, RRC_MEASUREMENT_REPORT)),

    # RRCReconfigurationComplete answering the RRCReconfiguration that adds the DRB of a PDU session,
    # which completes the PDU Session Resource Setup.
    "dcch_reconfig_complete_pdu_session": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE, (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3)
    ),

    # The security activation and UE capability transfer of the Initial Context Setup, answered by the
    # input rather than by the bring-up, so that both messages are mutated in the procedures that
    # wait for them.
    "initial_context_setup": steps(
        CU_CP_CONNECTED,
        (INITIAL_CONTEXT_SETUP, ""),
        (UL_DCCH_SRB1, SECURITY_MODE_COMPLETE),
        (UL_DCCH_SRB1, UE_CAPABILITY_INFORMATION),
    ),

    # SecurityModeFailure answering the SecurityModeCommand, sent unprotected as a UE sends it
    # (TS 38.331 section 5.3.4.3).
    "initial_context_setup_security_mode_failure": steps(
        CU_CP_CONNECTED, (INITIAL_CONTEXT_SETUP, ""), (UL_DCCH_SRB1_UNPROTECTED, SECURITY_MODE_FAILURE)
    ),

    # A PDU session set up, modified and released, each RRCReconfiguration answered in turn.
    "pdu_session_lifecycle": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
        (PDU_SESSION_MODIFICATION, ""),
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_0),
        (PDU_SESSION_RELEASE, ""),
        (UL_DCCH_SRB1, "0a00"),
    ),

    # The RRCReconfiguration of a PDU session left unanswered until its guard timer expires.
    "pdu_session_setup_timeout": steps(CU_CP_AWAITING_RECONFIGURATION_COMPLETE, (ADVANCE_TIME, "ff")),

    # NAS delivery, a UE context modification and the AMF releasing the UE.
    "amf_procedures": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
        (DL_NAS_TRANSPORT, ""),
        (UE_CONTEXT_MODIFICATION, ""),
        (AMF_UE_CONTEXT_RELEASE, ""),
    ),

    # A MeasurementReport naming the other cell of the DU, and the RRCReconfigurationComplete the UE
    # sends from that cell. The CU-CP opens the RRCReconfiguration of the handover with the transaction
    # ID after the one of the PDU session.
    "handover_intra_cu": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
        (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_2),
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_0),
    ),

    # A handover to the other cell of the DU and back, with the keys derived for each cell in turn.
    "handover_back_and_forth": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
        (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_2),
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_0),
        (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_0),
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_0),
    ),

    # A handover triggered by a periodic report rather than an event.
    "handover_periodic_report": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
        (UL_DCCH_SRB1, MEAS_REPORT_PERIODIC_TO_PCI_2),
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_0),
    ),

    # A handover the UE never completes, so that the target UE and then the source UE are released on
    # their timers.
    "handover_timeout": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
        (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_2),
        (ADVANCE_TIME, "ff"),
        (ADVANCE_TIME, "ff"),
    ),

    # A MeasurementReport naming the cell of another gNB, which the CU-CP hands the UE over to through
    # the AMF.
    "handover_ng": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
        (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_3),
    ),

    # A MeasurementReport for a measId the CU-CP never configured.
    "meas_report_unknown_meas_id": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
        (UL_DCCH_SRB1, MEAS_REPORT_UNKNOWN_MEAS_ID),
    ),

    # A radio link failure reported by the DU while a PDU session setup waits for the UE. The CU-CP
    # cancels the setup at once, so the late RRCReconfigurationComplete finds no UE context left.
    "du_release_during_pdu_session_setup": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE, (DU_UE_CONTEXT_RELEASE, ""), (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3)
    ),
}

# ---------------------------------------------------------------------------
# NGAP seeds
# ---------------------------------------------------------------------------
# Each NGAP seed message injected from the AMF. The Initial Context Setup
# Request drives the UE from connected to secured, so it is seeded against a
# connected UE; everything else against a secured one.
# ---------------------------------------------------------------------------
NGAP_CU_CP_STATES = {
    "initial_context_setup_request": CU_CP_CONNECTED,
}

NGAP_CU_CP_SEEDS = {
    "ngap_" + name: steps(NGAP_CU_CP_STATES.get(name, CU_CP_SECURED), (NGAP_PDU, data))
    for name, data in NGAP_SEEDS.items()
}

# The same procedure run twice against one UE.
NGAP_CU_CP_SEEDS["ngap_initial_context_setup_request_twice"] = steps(
    CU_CP_CONNECTED,
    (NGAP_PDU, NGAP_SEEDS["initial_context_setup_request"]),
    (NGAP_PDU, NGAP_SEEDS["initial_context_setup_request"]),
)

# NAS delivery followed by the release answering it: a minimal ordering between procedures.
NGAP_CU_CP_SEEDS["ngap_downlink_nas_transport_then_release"] = steps(
    CU_CP_SECURED,
    (NGAP_PDU, NGAP_SEEDS["downlink_nas_transport"]),
    (NGAP_PDU, NGAP_SEEDS["ue_context_release_command"]),
)

# ---------------------------------------------------------------------------
# Seeds mixing RRC and NGAP
# ---------------------------------------------------------------------------
MIXED_SEEDS = {
    # The AMF releasing the UE while a PDU session setup waits for the UE, and the late
    # RRCReconfigurationComplete of that setup.
    "ngap_release_during_pdu_session_setup": steps(
        CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
        (NGAP_PDU, NGAP_SEEDS["ue_context_release_command"]),
        (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
    ),

    # NAS delivered by the AMF, and a ULInformationTransfer from the UE.
    "ngap_downlink_nas_then_ul_information_transfer": steps(
        CU_CP_SECURED,
        (NGAP_PDU, NGAP_SEEDS["downlink_nas_transport"]),
        (UL_DCCH_SRB1, RRC_UL_INFORMATION_TRANSFER),
    ),
}

# ---------------------------------------------------------------------------
# XnAP seeds
# ---------------------------------------------------------------------------
# Messages of the Xn-C peer, packed from the generators of
# tests/unittests/xnap/xnap_test_messages.h. The harness points a message of a
# handover at the handover of the input, so the XnAP UE IDs they carry do not
# matter. The HandoverRequestAcknowledge is built by the harness, as the
# HandoverCommand it carries is larger than a step payload.
# ---------------------------------------------------------------------------
XNAP_SEEDS = {
    # HandoverRequest of the peer for a UE in the first cell of the DU, without the DRB-to-QoS-flow
    # mapping, which would not fit a step.
    "handover_request": (
        "00000080f6000006004900020005000700020040004e00090000f11000066c0000000f00070000f11002004000530080"
        "b8000107c07f00000118000c000000000000fe0d9f168ecba3379d8d9a1830b8230a07f827ac3c35c8a2a8b2c80e1118"
        "dd6601803b9aca00303b9aca00000001402000000101f07f0000010000303900001000000900006100217b8680ce811d"
        "1960097e360e1317000183f1300098a09a00000020400f13400389a00000000e268208010010134a0f00400000000000"
        "00400000002470010400002596501004000025965000523880084040080101002004002008010520500058400e000c00"
        "00f11000066c0000800000"
    ),
    # SNStatusTransfer of the peer, as the source of a handover into the CU-CP.
    "sn_status_transfer": "0001401f000003004900020000004f00020005000c400c000000000000000000000000",
    # HandoverCancel of the peer, as the source of a handover into the CU-CP.
    "handover_cancel": "00024022000004004900020000004f4002000500074002080000a000090000f11000066c0000",
    # HandoverPreparationFailure of the peer, as the target of a handover of the UE.
    "handover_preparation_failure": "4000000f000002004940020000000740020d00",
    # UEContextRelease of the peer, which ends a handover of the UE to it.
    "ue_context_release": "0006000f000002004900020001004f00020000",
    # RetrieveUEContextRequest of the peer for a UE that failed in the first cell of the DU.
    "retrieve_ue_context_request": "00030022000004001b0002000500520005400010000000150002abcd001a00060000066c0000",
    # XN Setup Response the CU-CP did not ask for.
    "xn_setup_response": (
        "20110046000003000e00080000f11000000674004b000d00000000070000f110000000200013002200000000040000f1"
        "1000067400000000070000f110410009a7340000004d08e00010"
    ),
}

XNAP_CU_CP_SEEDS = {"xnap_" + name: steps(CU_CP_SECURED, (XNAP_PDU, data)) for name, data in XNAP_SEEDS.items()}

XNAP_CU_CP_SEEDS.update(
    {
        # A MeasurementReport naming the cell of the peer, the HandoverRequestAcknowledge of the peer, and the
        # UEContextRelease that ends the handover once the UE arrived at the peer.
        "xn_handover": steps(
            CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
            (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
            (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_4),
            (XN_HANDOVER_REQUEST_ACK, ""),
            (XNAP_PDU, XNAP_SEEDS["ue_context_release"]),
        ),
        # The peer rejecting the handover of the UE.
        "xn_handover_preparation_failure": steps(
            CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
            (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
            (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_4),
            (XNAP_PDU, XNAP_SEEDS["handover_preparation_failure"]),
        ),
        # The peer never answering, so that the CU-CP cancels the handover.
        "xn_handover_preparation_timeout": steps(
            CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
            (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
            (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_4),
            (ADVANCE_TIME, "ff"),
        ),
        # The peer accepting the handover, and the UE never arriving at the peer.
        "xn_handover_execution_timeout": steps(
            CU_CP_AWAITING_RECONFIGURATION_COMPLETE,
            (UL_DCCH_SRB1, RRC_RECONFIGURATION_COMPLETE_3),
            (UL_DCCH_SRB1, MEAS_REPORT_A3_TO_PCI_4),
            (XN_HANDOVER_REQUEST_ACK, ""),
            (ADVANCE_TIME, "ff"),
        ),
        # A handover from the peer into the CU-CP, its SNStatusTransfer, and the peer cancelling it.
        "xnap_incoming_handover_cancelled": steps(
            CU_CP_SECURED,
            (XNAP_PDU, XNAP_SEEDS["handover_request"]),
            (XNAP_PDU, XNAP_SEEDS["sn_status_transfer"]),
            (XNAP_PDU, XNAP_SEEDS["handover_cancel"]),
        ),
    }
)

# ---------------------------------------------------------------------------
# Seeds of each fuzz target, with the name of its corpus sub-directory
# ---------------------------------------------------------------------------
CORPORA = {
    "cu_cp_fuzzer": ("cu_cp", {**RRC_CU_CP_SEEDS, **NGAP_CU_CP_SEEDS, **MIXED_SEEDS, **XNAP_CU_CP_SEEDS}),
}
