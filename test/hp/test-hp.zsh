#!/bin/zsh -f
# Runs the mchp (MCSH HP) test cases in test/hp.
#
# Each case is test/hp/LABEL.mc, given to bin/mchp on stdin.  Directives
# are the same as test/script (see test/test-lib.zsh), written as hash
# comments so mchp does not print them:
#   # TEST:EXPECT: TEXT     TEXT must appear in the output
#   # TEST:NOEXPECT: TEXT   TEXT must not appear in the output
#   # TEST:FAIL             mchp must exit non-zero
#
# Usage: test-hp.zsh [LABEL...]     (no LABEL: run all cases)
# VALGRIND=1 runs mchp under valgrind (test/vg.sh).
# The output of each case is kept as test/hp/LABEL.out (gitignored).

THIS=${0:h:A}
source $THIS/../test-lib.zsh

cd $THIS/../.. || exit 1
export MCSH_AUTO=0

VALGRIND=${VALGRIND:-0}
if (( VALGRIND ))
then
  RUN=( test/vg.sh bin/mchp )
else
  RUN=( bin/mchp )
fi

LABELS=( ${*} )
if (( ${#LABELS} == 0 ))
then
  LABELS=( $THIS/*.mc )
  LABELS=( ${LABELS:t:r} )
fi

FAILED=0
for LABEL in $LABELS
do
  TEST=$THIS/$LABEL.mc
  OUT=$THIS/$LABEL.out
  if [[ ! -f $TEST ]]
  then
    print "test-hp.zsh: does not exist: $TEST"
    FAILED=1
    continue
  fi
  if grep -q "TEST:SKIP" $TEST
  then
    print "SKIP: $LABEL"
    continue
  fi
  $RUN < $TEST > $OUT 2>&1
  CODE=$?
  OK=1

  if grep -q "TEST:FAIL" $TEST
  then
    if (( CODE == 0 ))
    then
      print "test-hp.zsh: expected failure, exit 0"
      OK=0
    fi
  elif (( CODE != 0 ))
  then
    print "test-hp.zsh: exit code $CODE"
    OK=0
  fi

  if ! MISSING=$( test_missing_expects $TEST $OUT )
  then
    print "test-hp.zsh: $MISSING"
    OK=0
  fi
  if ! UNEXPECTED=$( test_unexpected_present $TEST $OUT )
  then
    print "test-hp.zsh: $UNEXPECTED"
    OK=0
  fi

  if (( OK ))
  then
    print "TEST OK: $LABEL"
  else
    print "TEST FAILED: $LABEL"
    FAILED=1
  fi
done

exit $FAILED
