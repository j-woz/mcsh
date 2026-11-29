
# TEST:SKIP
# TEST:EXPECT: starting
# TEST:EXPECT: FOUND

filter F {
  BEGIN { print "starting" }
  { $1 == "A" } { print "FOUND" }
}
fp = (( open 9201-mck-1.data r ))
stream $F $fp
