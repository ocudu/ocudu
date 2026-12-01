// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "dft_processor_fftw_impl.h"
#include "ocudu/ocuduvec/conversion.h"
#include "ocudu/support/ocudu_assert.h"
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace ocudu;

std::mutex dft_processor_fftw_impl::mutex_init = {};

dft_processor_fftw_impl::fftw_wisdom_filename dft_processor_fftw_impl::wisdom_filename =
    dft_processor_fftw_impl::fftw_wisdom_filename();

unsigned dft_processor_fftw_impl::fftw_count = 0;

static void dft_processor_fftw_import_wisdom(const char* full_path)
{
  // lockf needs a file descriptor open for writing, so this must be r+.
  std::FILE* fd = std::fopen(full_path, "r+");

  // Check that wisdom file exists.
  if (fd == nullptr) {
    return;
  }

  // Lock and import wisdom file.
  if (lockf(fileno(fd), F_LOCK, 0) == -1) {
    fmt::print(stderr, "Error locking FFTW wisdom file.\n");
    std::fclose(fd);
    return;
  }
  fftwf_import_wisdom_from_file(fd);
  if (lockf(fileno(fd), F_ULOCK, 0) == -1) {
    fmt::print(stderr, "Error unlocking FFTW wisdom file.\n");
    std::fclose(fd);
    return;
  }
  std::fclose(fd);
}

/// \brief Exports the FFTW wisdom to a file shared by concurrent processes.
///
/// Truncates, writes and flushes the file while holding an exclusive \c lockf lock. A concurrent import takes the same
/// lock, so it never reads an empty or partial file. Creates the file if it does not exist. Returns silently if the
/// file cannot be opened.
///
/// \note \c lockf locks belong to the process, so they do not exclude threads of the same process. The caller holds
/// \c dft_processor_fftw_impl::mutex_init for that.
///
/// \param[in] full_path Path of the wisdom file.
static void dft_processor_fftw_export_wisdom(const char* full_path)
{
  // Permissions of a newly created file, corresponds to 0666.
  static constexpr mode_t open_create_permission_flags = S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH;

  // Open the wisdom file for reading and writing, or create it. Do not truncate it before taking the lock, as other
  // processes may be reading it. For this reason, do not use fopen() with mode "w".
  int fd_num = ::open(full_path, O_RDWR | O_CREAT, open_create_permission_flags);
  if (fd_num < 0) {
    return;
  }

  // Wrap the descriptor in a stream, as FFTW exports the wisdom to a FILE pointer. fdopen() never truncates the file.
  // Mode "r+" matches the O_RDWR access of the descriptor. From here on, std::fclose(fd) also closes fd_num.
  std::FILE* fd = ::fdopen(fd_num, "r+");
  if (fd == nullptr) {
    ::close(fd_num);
    return;
  }

  // Lock the bytes in the range [0, inf), that is, the whole file. The offset is 0 right after opening the file.
  // Closing the file releases the lock, so the error paths below only need std::fclose(fd).
  if (::lockf(fd_num, F_LOCK, 0) == -1) {
    fmt::print(stderr, "Error locking FFTW wisdom file: {}.\n", ::strerror(errno));
    std::fclose(fd);
    return;
  }

  // Discard the previous wisdom, as a shorter export would otherwise leave stale bytes at the end of the file.
  if (::ftruncate(fd_num, 0) == -1) {
    fmt::print(stderr, "Error truncating FFTW wisdom file: {}.\n", ::strerror(errno));
    std::fclose(fd);
    return;
  }

  // Export the wisdom to the stream buffer. FFTW only calls fwrite(), so part or all of the data may still be in the
  // buffer when it returns.
  fftwf_export_wisdom_to_file(fd);

  // Write the buffered data to the file while the lock is held. Without this, std::fclose(fd) writes it after the
  // unlock, and a concurrent import may read an empty or partial file.
  if (std::fflush(fd) != 0) {
    fmt::print(stderr, "Error writing FFTW wisdom file: {}.\n", ::strerror(errno));
  }

  // Go back to offset 0, as lockf() unlocks from the current offset and the flush moved it to the end of the file.
  std::rewind(fd);

  // Unlock the bytes in the range [0, inf), the same range that was locked.
  if (::lockf(fd_num, F_ULOCK, 0) == -1) {
    fmt::print(stderr, "Error unlocking FFTW wisdom file: {}.\n", ::strerror(errno));
  }
  std::fclose(fd);
}

dft_processor_fftw_impl::fftw_wisdom_filename::fftw_wisdom_filename()
{
  // Make sure data does not contain any text.
  clear();

  // Default FFT wisdom file inside home directory.
  static const char* FFTW_WISDOM_FILE = "%s/.ocudu_fftwisdom";

  // Get the user home directory from environment.
  const char* homedir = getenv("HOME");

  // If the environment variable is not set, try to get it from the user database.
  if (homedir == nullptr) {
    // Get user entry in users database.
    const passwd* pwuid = getpwuid(getuid());
    if (pwuid == nullptr) {
      fmt::println("Failed to load home directory: {}. Skipping wisdom load/save.", ::strerror(errno));
      return;
    }

    // Get home directory from user database entry.
    homedir = pwuid->pw_dir;
    if (homedir == nullptr) {
      fmt::println("Home dir is not available. Skipping wisdom load/save.");
      return;
    }
  }

  // Create full path to the wisdom file.
  int n = std::snprintf(data.data(), data.size(), FFTW_WISDOM_FILE, homedir);
  if (n == 0 || n == 256) {
    fmt::println("Default FFTW wisdom path exceeds the maximum length. HOME={}. Skipping wisdom load/save.", homedir);
    return;
  }
}

dft_processor_fftw_impl::dft_processor_fftw_impl(const dft_processor_fftw_configuration& fftw_config,
                                                 const configuration&                    dft_config) :
  dir(dft_config.dir), input(dft_config.size), output(dft_config.size)
{
  // Avoid that two or more plan creations are called at same time.
  std::lock_guard<std::mutex> lock(mutex_init);

  // Load FFT wisdom if it is not marked to avoid.
  if (!fftw_config.avoid_wisdom) {
    // Use file name given in the configuration by default.
    if (!fftw_config.wisdom_filename.empty()) {
      wisdom_filename = fftw_config.wisdom_filename;
    }

    // If no file name is given, get default.
    if (wisdom_filename.empty()) {
      wisdom_filename = fftw_wisdom_filename();
    }

    // Load FFTW wisdom from file name if it is available.
    if (!wisdom_filename.empty()) {
      dft_processor_fftw_import_wisdom(wisdom_filename.get());
    }
  }

  // Prepare FFTW plan creation arguments.
  int            fftw_size   = static_cast<int>(dft_config.size);
  fftwf_complex* fftw_input  = (fftwf_complex*)input.data();
  fftwf_complex* fftw_output = (fftwf_complex*)output.data();
  unsigned fftw_flags = static_cast<std::underlying_type_t<fftw_plan_optimization>>(fftw_config.optimization_flag);
  int      fftw_sign  = (dir == direction::DIRECT) ? FFTW_FORWARD : FFTW_BACKWARD;

  // Set FFTW plan creation duration limit.
  if (std::isnormal(fftw_config.plan_creation_timeout_s) && (fftw_config.plan_creation_timeout_s > 0)) {
    fftwf_set_timelimit(fftw_config.plan_creation_timeout_s);
  }

  // Create plan.
  plan = fftwf_plan_dft_1d(fftw_size, fftw_input, fftw_output, fftw_sign, fftw_flags);

  // Make sure plan is valid.
  ocudu_assert(plan != nullptr,
               "FFTW Plan creation for size={} dir={} failed.",
               fftw_size,
               dft_processor::direction_to_string(dir).c_str());

  // Count as another successful instance.
  ++fftw_count;
}

dft_processor_fftw_impl::~dft_processor_fftw_impl()
{
  // Avoid that two or more plan creations are called at same time.
  std::lock_guard<std::mutex> lock(mutex_init);

  // Save wisdom if it was loaded.
  if (!wisdom_filename.empty()) {
    // Save the FFT wisdom file with the same name it was loaded.
    dft_processor_fftw_export_wisdom(wisdom_filename.get());

    // Make sure other instances do not save the FFTW wisdom file.
    wisdom_filename.clear();
  }

  // Destroy FFTW plan.
  fftwf_destroy_plan(plan);

  // Decrease FFTW instance counter.
  --fftw_count;

  // Clean up if this is the last destroyed instance.
  if (fftw_count == 0) {
    fftwf_cleanup();
  }
}

span<const cf_t> dft_processor_fftw_impl::run()
{
  // Execute FFTW plan.
  fftwf_execute(plan);

  // Return the view of the output data.
  return output;
}

void dft_processor_fftw_impl::run(span<ci16_t> out)
{
  ocudu_assert(out.size() == get_size(),
               "The DFT output size (i.e., {}) is not equal to the DFT size (i.e., {}).",
               out.size(),
               get_size());
  ocuduvec::convert(out, run(), 1.0F);
}
