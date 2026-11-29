# TEST:FAIL
# TEST:EXPECT: out of range
L=(( list ))
+ $L a
- $L 5
