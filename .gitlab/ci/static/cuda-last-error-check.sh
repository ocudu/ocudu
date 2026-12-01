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

# A discard is a call whose result nobody takes, wherever the statement sits. What is not a discard
# is blanked out first: comments, string literals and character literals, and the forms that do take
# the result, which are (void), an assignment and a return. A character literal is known by its
# shape, so an apostrophe that separates the digits of a number is ordinary text. The blanking reads
# each file from its first line, because a block comment opened on one line hides the lines that
# follow it, and it carries the unfinished statement from one line to the next, because an
# assignment can put the call on a line of its own. A line carrying both a deliberate discard and a
# forgotten one is therefore still reported, and the report quotes the line as it is written.
discards=$(echo "${files}" | tr '\n' '\0' | xargs -0 awk '
function strip(line,   res, quote, apos, block, comment, first, kind, ch, held) {
  res = ""
  while (length(line) > 0) {
    if (in_block) {
      first = index(line, "*/")
      if (first == 0) {
        return res
      }
      line     = substr(line, first + 2)
      in_block = 0
      continue
    }
    quote   = index(line, "\"")
    apos    = index(line, "\047")
    block   = index(line, "/*")
    comment = index(line, "//")
    first   = 0
    kind    = ""
    if (quote > 0) {
      first = quote
      kind  = "quote"
    }
    if (apos > 0 && (first == 0 || apos < first)) {
      first = apos
      kind  = "apos"
    }
    if (block > 0 && (first == 0 || block < first)) {
      first = block
      kind  = "block"
    }
    if (comment > 0 && (first == 0 || comment < first)) {
      first = comment
      kind  = "comment"
    }
    if (first == 0) {
      return res line
    }
    res = res substr(line, 1, first - 1)
    if (kind == "comment") {
      return res
    }
    if (kind == "block") {
      line     = substr(line, first + 2)
      in_block = 1
      continue
    }
    if (kind == "apos") {
      held = literal(substr(line, first))
      if (held == 0) {
        res  = res substr(line, first, 1)
        line = substr(line, first + 1)
        continue
      }
      line = substr(line, first + held)
      res  = res " "
      continue
    }
    line = substr(line, first + 1)
    while (length(line) > 0) {
      ch = substr(line, 1, 1)
      if (ch == "\\") {
        line = substr(line, 3)
        continue
      }
      line = substr(line, 2)
      if (ch == "\"") {
        break
      }
    }
    res = res " "
  }
  return res
}
function literal(text) {
  if (text ~ ("^\047\\\\.\047")) {
    return 4
  }
  if (text ~ ("^\047[^\047\\\\]\047")) {
    return 3
  }
  return 0
}
function unfinished(text,   i, ch) {
  for (i = length(text); i >= 1; i--) {
    ch = substr(text, i, 1)
    if (ch == ";" || ch == "{" || ch == "}") {
      return substr(text, i + 1)
    }
  }
  return text
}
FNR == 1 {
  in_block = 0
  carry    = ""
}
{
  statement = carry " " strip($0)
  carry     = unfinished(statement)
  taken     = statement
  gsub(/(\(void\)|=|return)[[:space:]]*(::)?cudaGetLastError[[:space:]]*\([[:space:]]*\)[[:space:]]*;/, "", taken)
  if (taken ~ /(::)?cudaGetLastError[[:space:]]*\([[:space:]]*\)[[:space:]]*;/) {
    printf "%s:%d:%s\n", FILENAME, FNR, $0
  }
}
')
if [ -n "${discards}" ]; then
  echo "${discards}"
  echo "::error::A discarded cudaGetLastError() has to say so, write (void)cudaGetLastError()"
  exit_code=1
fi

if [ ${exit_code} -eq 0 ]; then
  echo "No unsafe read of the CUDA latched error found."
fi

exit ${exit_code}
