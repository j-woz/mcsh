#!/bin/zsh -f
# Shared helpers for the test runners (test/script/test.sh, test/hp/).
# Source this file; it defines functions only.
#
# Directives are read from a test file as "TEST:NAME: TEXT" lines, where
# TEXT runs to the end of the line.

# test_directive FILE NAME
#   Print the TEXT of every "TEST:NAME: TEXT" line in FILE, one per line.
test_directive() {
  sed -n "s/.*TEST:$2: \(.*\)/\1/p" "$1"
}

# test_has_directive FILE NAME
#   True if FILE has a "TEST:NAME:" line.
test_has_directive() {
  grep -q "TEST:$2:" "$1"
}

# test_missing_expects FILE OUTPUT
#   For each TEST:EXPECT: text not found in OUTPUT, print
#   "expected output missing: 'TEXT'".  Return 0 if none are missing.
test_missing_expects() {
  local rc=0 text
  local -a texts
  texts=( ${(f)"$(test_directive "$1" EXPECT)"} )
  for text in $texts
  do
    if ! grep -F -q -- "$text" "$2"
    then
      print "expected output missing: '$text'"
      rc=1
    fi
  done
  return $rc
}

# test_unexpected_present FILE OUTPUT
#   For each TEST:NOEXPECT: text found in OUTPUT, print
#   "unexpected output: 'TEXT'".  Return 0 if none are found.
test_unexpected_present() {
  local rc=0 text
  local -a texts
  texts=( ${(f)"$(test_directive "$1" NOEXPECT)"} )
  for text in $texts
  do
    if grep -F -q -- "$text" "$2"
    then
      print "unexpected output: '$text'"
      rc=1
    fi
  done
  return $rc
}
