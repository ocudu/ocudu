#!/bin/bash

# SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
# SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
# SPDX-License-Identifier: BSD-3-Clause-Open-MPI


# Fails if the CUDA latched error is read in a way that leaves it latched, or discarded without saying so.
#
# A CUDA call that fails latches its error until something reads it with cudaGetLastError(). cudaPeekAtLastError()
# reports the error and leaves it latched, so the next read of the latched error reports a failure that belongs to
# an earlier call. Use check_last_cuda_error(), which reads the error through cudaGetLastError() and clears it.
# A deliberate discard says so with (void), so that a reader can tell it apart from a result that was forgotten.

files=$(git ls-files -- \
    '*.c' '*.cc' '*.c++' '*.cxx' '*.cl' '*.cpp' '*.cu' '*.h' '*.hh' '*.hpp' '*.h.in' \
    ':(exclude)*/bundled/*' ':(exclude)*/external/*')

if [ -z "${files}" ]; then
  echo "::error::No source files found, is this a repository checkout?"
  exit 1
fi

exit_code=0

peeks=$(echo "${files}" | tr '\n' '\0' | xargs -0 grep -Hn 'cudaPeekAtLastError')
if [ -n "${peeks}" ]; then
  echo "${peeks}"
  echo "::error::cudaPeekAtLastError leaves the error latched, use check_last_cuda_error() instead"
  exit_code=1
fi

# A discard is a call whose result nobody takes, wherever the statement sits on the line. What is
# not a discard is blanked out first: commented-out text, and the forms that do take the result,
# which are (void), an assignment and a return. A line carrying both a deliberate discard and a
# forgotten one is therefore still reported.
call='(::)?cudaGetLastError[[:space:]]*\([[:space:]]*\)[[:space:]]*;'
discards=$(echo "${files}" | tr '\n' '\0' | xargs -0 grep -HnE "${call}" |
    sed -E 's;/\*[^*]*\*/;;g' |
    sed -E 's;//.*;;' |
    sed -E "s/(\(void\)|=|return)[[:space:]]*${call}//g" |
    grep -E "${call}")
if [ -n "${discards}" ]; then
  echo "${discards}"
  echo "::error::A discarded cudaGetLastError() has to say so, write (void)cudaGetLastError()"
  exit_code=1
fi

if [ ${exit_code} -eq 0 ]; then
  echo "No unsafe read of the CUDA latched error found."
fi

exit ${exit_code}
