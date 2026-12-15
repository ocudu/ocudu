// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#pragma once

#include "apps/helpers/metrics/metrics_config.h"
#include "ocudu/ocudulog/logger.h"
#include <optional>
#include <string>

namespace ocudu {

/// Expert upper physical layer configuration.
struct du_low_unit_expert_upper_phy_config {
  /// \brief Sets the maximum allowed downlink processing delay in slots.
  ///
  /// Higher values increase the downlink processing pipeline length, which improves performance and stability for
  /// demanding cell configurations, such as using large bandwidths or higher order MIMO. Higher values also increase
  /// the round trip latency of the radio link.
  unsigned max_processing_delay_slots = 5U;
  /// \brief Correction factor for the PRACH detection threshold.
  ///
  /// Scales the default PRACH detection threshold for the current configuration by the given value. For instance,
  /// setting prach_th_correction_factor to 0.8 implies that the detector will use a threshold value that is 80% of
  /// the default value for the given PRACH configuration: as a result, both the detection probability and the false
  /// alarm probability will increase.
  float prach_th_correction_factor = 1.0F;
  /// Number of PUSCH LDPC decoder iterations.
  unsigned pusch_decoder_max_iterations = 6;
  /// Set to true to enable the PUSCH LDPC decoder early stop.
  bool pusch_decoder_early_stop = true;
  /// Set to true for forcing the LDPC decoder to decode even if the number of soft bits is insufficient.
  bool pusch_decoder_force_decoding = false;
  /// \brief Selects a PUSCH SINR calculation method.
  ///
  /// Available methods:
  /// -\c channel_estimator: SINR is calculated by the channel estimator using the DM-RS.
  /// -\c post_equalization: SINR is calculated using the post-equalization noise variances of the equalized RE.
  /// -\c evm: SINR is obtained from the EVM of the PUSCH symbols.
  std::string pusch_sinr_calc_method = "post_equalization";
  /// \brief PUSCH channel estimator frequency-domain smoothing strategy.
  ///
  /// Use one of these options:
  /// - \c filter: applies a low pass filter to the channel estimates, or
  /// - \c mean: averages the channel estimates, or
  /// - \c none: it does not apply any smoothing strategy.
  std::string pusch_channel_estimator_fd_strategy = "filter";
  /// \brief PUSCH channel estimator time-domain interpolation strategy.
  ///
  /// Use one of these options:
  /// - \c average: averages the DM-RS in time domain, or
  /// - \c interpolate: performs linear interpolation between the OFDM symbols containing DM-RS.
  ///
  /// The \c average strategy is more robust against noise and interference while \c interpolate is more robust for
  /// fast fading channels.
  std::string pusch_channel_estimator_td_strategy = "interpolate";
  /// PUSCH channel estimator CFO compensation.
  bool pusch_channel_estimator_cfo_compensation = false;
  /// \brief PUSCH channel equalizer algorithm.
  ///
  /// Use one of these options:
  /// - \c zf: use zero-forcing algorithm, or
  /// - \c mmse: use minimum mean square error algorithm.
  std::string pusch_channel_equalizer_algorithm = "mmse";
  /// Enable DOA features.
  bool doa_enabled = false;
  /// Distance between antenna elements, normalized with respect to the wavelength. Only meaningful if \ref doa_enabled
  /// is set to true.
  float doa_antenna_distance_over_wavelength = 0.5F;
  /// Cross-polarization flag: set to true if the array elements consist of two collocated antennas with orthogonal
  /// polarizations. Only meaningful if \ref doa_enabled is set to true.
  bool doa_cross_polarized = false;
  /// \brief Request headroom size in slots.
  ///
  /// The request headroom size is the number of delayed slots that the upper physical layer will accept, ie, if the
  /// current slot is M, the upper phy will consider the slot M - nof_slots_request_headroom as valid and process it.
  unsigned nof_slots_request_headroom = 0U;
  /// \brief Allows resource grid requests on empty uplink slots.
  ///
  /// An uplink slot is considered empty when it does not contain PUCCH/PUSCH/SRS PDUs.
  bool allow_request_on_empty_uplink_slot = false;
  /// Enables the PHY tap plugin if present.
  bool enable_phy_tap = false;
  /// PHY tap plugin arguments.
  std::string phy_tap_arguments;
  /// \brief FFT implementation type used by the physical layer.
  ///
  /// Selects an FFT from a list of supported implementations. If set to auto, the physical layer selects the FFT type
  /// from the available options based on a predetermined order. It applies to the upper physical layer and to the
  /// lower physical layer of the SDR radio unit, if selected.
  ///
  /// Use one of these options:
  /// - \c auto: The fastest implementation, based on a pre-determined order.
  /// - \c hwy: Google Highway, with the best architecture that the CPU supports;
  /// - \c hwy:<arch>: Google Highway, with the given architecture;
  /// - \c fftw: FFTW, with a profile based on the build type and options;
  /// - \c fftw_fast: FFTW, with an optimal profile that takes longer to load;
  /// - \c fftw_slow: FFTW, with a suboptimal profile that loads faster;
  /// - \c fftz: AOCL-FFTZ; or
  /// - \c generic: generic DFT, it does not support all DFT sizes.
  /// \warning An error is thrown if the chosen FFT type does not exist, or if the implementation is not available.
  std::string dft_processor_type = "auto";
};

/// DU low receive symbols print trigger configuration.
struct du_low_unit_rx_symbol_trigger_config {
  /// \brief PRACH buffer print trigger: RSSI threshold in decibels.
  ///
  /// Saves the PRACH buffer in the file when the RSSI is above the selected threshold. Set to infinity for not saving
  /// any PRACH buffer.
  float prach_threshold_rssi_dB = std::numeric_limits<float>::infinity();
  /// \brief UL resource grid print trigger: save the uplink grid when PUSCH message is not decoded successfully.
  ///
  /// Set to true for saving the uplink resource grid when a CRC check fails.
  bool pusch_on_ko = false;
  /// \brief UL resource grid print trigger: save the uplink grid when the measured SINR in a PUSCH message is below
  /// the threshold.
  ///
  /// Saves the uplink resource grid in the file when a PUSCH SINR for a slot is below the given threshold. Set to
  /// minus infinity for disabling this trigger.
  float pusch_threshold_sinr_dB = -std::numeric_limits<float>::infinity();
  /// \brief UL resource grid print trigger: save the uplink grid when the number of decoder iterations is above the
  /// threshold.
  ///
  /// Saves the uplink resource grid in the file when a PUSCH transmission in a slot required more decoder iterations
  /// than the given threshold. Set to infinity for disabling this trigger.
  float pusch_threshold_iter = std::numeric_limits<float>::infinity();
  /// \brief UL resource grid print trigger: save the uplink grid when a PUCCH message is not received successfully.
  ///
  /// Set to true for saving the uplink resource grid when the UCI of a PUCCH transmission carrying HARQ-ACK or CSI
  /// bits is invalid, that is, when the CRC check fails (Formats 2, 3 and 4) or when no transmission is detected
  /// (Formats 0 and 1). Occasions carrying only SR are ignored.
  bool pucch_on_ko = false;
  /// \brief UL resource grid print trigger: save the uplink grid when the measured SINR in a PUCCH message is below
  /// the threshold.
  ///
  /// Saves the uplink resource grid in the file when a PUCCH transmission is received successfully and its SINR is
  /// below the given threshold. Set to minus infinity for disabling this trigger.
  float pucch_threshold_sinr_dB = -std::numeric_limits<float>::infinity();
  /// \brief UL resource grid print trigger: save the uplink grid when the measured RSRP in an SRS message is above the
  /// threshold.
  ///
  /// Saves the uplink resource grid in the file when the slot contains SRS and the measured SRS RSRP is above the given
  /// threshold. Set to infinity for disabling this trigger.
  float srs_threshold_rsrp_dB = std::numeric_limits<float>::infinity();
};

/// DU low receive symbols printer configuration.
struct du_low_unit_rx_symbols_printer_config {
  /// Set to a valid file path to print the received symbols.
  std::string filename;
  /// Set to a valid Rx port number or empty for all ports.
  std::optional<unsigned> port = 0;
  /// Print triggers.
  du_low_unit_rx_symbol_trigger_config triggers;
};

/// DU low logging functionalities.
struct du_low_unit_logger_config {
  /// Upper physical layer log level.
  ocudulog::basic_levels phy_level = ocudulog::basic_levels::warning;
  /// Hardware Abstraction Layer log level.
  ocudulog::basic_levels hal_level = ocudulog::basic_levels::warning;
  /// Set to true to log broadcasting messages and all PRACH opportunities.
  bool broadcast_enabled = false;
  /// Maximum number of bytes to write when dumping hex arrays.
  int hex_max_size = 0;
  /// Physical layer receive symbol printer configuration.
  du_low_unit_rx_symbols_printer_config phy_rx_symbol_printer;
};

/// DU low tracing functionalities.
struct du_low_unit_tracer_config {
  /// \brief Whether to enable tracing of the physical layer executors.
  bool executor_tracing_enable = false;
};

/// Expert threads configuration of the gNB app.
struct du_low_unit_expert_threads_config {
  /// Codeblock batch length for ensuring synchronous processing within the flexible PDSCH processor implementation.
  static constexpr unsigned synchronous_cb_batch_length = std::numeric_limits<unsigned>::max();
  /// Codeblock default batch length.
  static constexpr unsigned default_cb_batch_length = 4;
  /// Concurrency value that indicates no limitation on the number of threads.
  static constexpr unsigned concurrency_unlimited = 0;
  /// Concurrency value that indicates the number of threads must be automatically derived.
  static constexpr unsigned concurrency_auto = std::numeric_limits<unsigned>::max();

  /// \brief PDSCH processor type.
  ///
  /// Use of one of these options:
  /// - \c auto: selects \c flexible implementation, or
  /// - \c generic: for using unoptimized PDSCH processing, or
  /// - \c flexible: for using a memory optimized processor if the number of codeblocks is smaller than \c
  /// pdsch_cb_batch_length, or a performance-optimized implementation that processes code blocks in parallel otherwise.
  std::string pdsch_processor_type = "auto";
  /// \brief PDSCH codeblock-batch length per thread (flexible PDSCH processor only).
  ///
  /// Set it to \c pdsch_cb_batch_length_sync for guaranteeing synchronous processing with the most memory-optimized
  /// processor.
  unsigned pdsch_cb_batch_length = default_cb_batch_length;
  /// \brief Maximum concurrency level for PUCCH.
  ///
  /// Maximum number of threads that can concurrently process Physical Uplink Control Channel (PUCCH). Set to
  /// \c concurrency_unlimited for no limitation.
  unsigned max_pucch_concurrency = concurrency_unlimited;
  /// \brief Maximum joint concurrency level for PUSCH and SRS.
  ///
  /// Maximum number of threads that can concurrently process Physical Uplink Shared Channel (PUSCH) and Sounding
  /// Reference Signals (SRS). Set to \c concurrency_unlimited for no limitation, or to \c concurrency_auto to derive it
  /// from the cell bandwidth, number of cells and maximum number of layers.
  ///
  /// The \c concurrency_auto value does not depend on the number of main pool threads. If the resulting limit is lower
  /// than the number of main pool threads, PUSCH and SRS processing does not use all of them.
  unsigned max_pusch_and_srs_concurrency = concurrency_auto;
  /// \brief Maximum concurrency level for PDSCH processing.
  ///
  /// Maximum number of threads that can concurrently process Physical Downlink Shared Channel (PDSCH). Set to zero for
  /// no limitation.
  ///
  /// This parameter is necessary when hardware acceleration is used to limit the number of threads accessing the
  /// physical resources.
  unsigned max_pdsch_concurrency = concurrency_unlimited;
};

/// Expert configuration of the gNB app.
struct du_low_unit_expert_execution_config {
  /// Expert thread configuration of the gNB app.
  du_low_unit_expert_threads_config threads;
};

/// Hardware-accelerated PDSCH encoder configuration of the DU low.
struct hwacc_pdsch_appconfig {
  /// \brief Number of hardware-accelerated PDSCH encoding functions.
  unsigned nof_hwacc;
  /// \brief Operation mode of the PDSCH encoder (CB = true, TB = false [default]).
  bool cb_mode = false;
  /// \brief Maximum supported buffer size in bytes (CB mode will be forced for larger TBs). Only used in TB mode to
  /// size the mbufs.
  ///
  /// Set to the maximum supported size by default.
  std::optional<unsigned> max_buffer_size;
  /// \brief Type of hardware queue usage (dedicated = true [default], shared = false). In case of a shared usage, the
  /// accelerated function needs to reserve a hardware-queue for each operation.
  bool dedicated_queue = true;
};

/// Hardware-accelerated PUSCH decoder configuration of the DU low.
struct hwacc_pusch_appconfig {
  /// \brief Number of hardware-accelerated PUSCH decoding functions.
  unsigned nof_hwacc;
  /// \brief Size of the HARQ context repository.
  ///
  /// Set to the maximum number of CBs supported by the gNB config by default.
  std::optional<unsigned> harq_context_size;
  /// \brief Force using the host memory to implement the HARQ buffer (disabled by default).
  bool force_local_harq = false;
  /// \brief Type of hardware queue usage (dedicated = true [default], shared = false). In case of a shared usage, the
  /// accelerated function needs to reserve a hardware-queue for each operation.
  bool dedicated_queue = true;
};

/// BBDEV configuration of the DU low.
struct bbdev_appconfig {
  /// \brief Type of BBDEV hardware-accelerator.
  std::string hwacc_type;
  /// \brief ID of the BBDEV-based hardware-accelerator.
  unsigned id;
  /// \brief Structure providing the configuration of hardware-accelerated PDSCH encoding functions.
  std::optional<hwacc_pdsch_appconfig> pdsch_enc;
  /// \brief Structure providing the configuration of hardware-accelerated PUSCH decoding functions.
  std::optional<hwacc_pusch_appconfig> pusch_dec;
  /// \brief Size (in bytes) of each DPDK memory buffer (mbuf) used to exchange unencoded and unrate-matched messages
  /// with the accelerator.
  ///
  /// Set to the maximum supported size by default.
  std::optional<unsigned> msg_mbuf_size;
  /// \brief Size (in bytes) of each DPDK memory buffer (mbuf) used to exchange encoded and rate-matched messages with
  /// the accelerator.
  ///
  /// Set to the maximum supported size by default.
  std::optional<unsigned> rm_mbuf_size;
  /// \brief Number of DPDK memory buffers (mbufs) in each memory pool.
  ///
  /// Set to the maximum number of CBs supported by the gNB config by default.
  std::optional<unsigned> nof_mbuf;
};

/// HAL configuration of the DU low.
struct du_low_unit_hal_config {
  /// BBDEV-based hardware-accelerator arguments.
  std::optional<bbdev_appconfig> bbdev_hwacc;
};

/// CUDA configuration of the DU low.
struct du_low_unit_cuda_config {
  /// \brief PRACH detection acceleration mode.
  ///
  /// Use one of these options:
  /// - \c auto: offload the detection to an NVIDIA GPU when the build and the host provide one, or
  /// - \c enabled: offload the detection and refuse to start when no GPU is available, or
  /// - \c disabled: detect on the CPU side.
  std::string prach_acceleration_mode = "auto";
};

/// Metrics configuration of the DU low.
struct du_low_unit_metrics_config {
  app_helpers::metrics_config common_metrics_cfg;
  bool                        enable_du_low = false;
};

/// Power calibration factors.
struct power_calibration_factors {
  /// Value in dBm at the antenna connector equivalent to 0 dBFS for a configured \c rx_gain_dB of 0 dB. When using
  /// an SDR Radio Unit, the configured radio receive gain is subtracted automatically; for Open Fronthaul, the receive
  /// gain applied by the O-RU is not visible to this application unit and must be accounted for manually.
  float dbfs_to_dbm_conversion_factor = 0.0F;
  /// Value in dB relative to Full Scale (dBFS) equivalent to 0 dB in normalized units, i.e., as coming from the
  /// physical layer.
  float db_to_dbfs_conversion_factor = 0.0F;
};

/// DU low configuration.
struct du_low_unit_config {
  /// Loggers.
  du_low_unit_logger_config loggers;
  /// Tracers.
  du_low_unit_tracer_config tracer;
  /// Expert physical layer configuration.
  du_low_unit_expert_upper_phy_config expert_phy_cfg;
  /// Expert execution parameters for the DU low.
  du_low_unit_expert_execution_config expert_execution_cfg;
  /// HAL configuration.
  std::optional<du_low_unit_hal_config> hal_config;
  /// \brief CUDA configuration.
  ///
  /// Holds no value where the configuration carries no \c cuda section. The acceleration then
  /// runs on the default of \ref du_low_unit_cuda_config::prach_acceleration_mode, as it does for
  /// a \c cuda section that sets nothing.
  std::optional<du_low_unit_cuda_config> cuda_cfg;
  /// Metrics configuration.
  du_low_unit_metrics_config metrics_cfg;
  /// Power calibration factors.
  power_calibration_factors power_calibration;
};

} // namespace ocudu
