# TEST:EXPECT: dropped
# Dropping a whole list releases its items: no leak (checked with valgrind -l)
L=(( list ))
+ $L a b c d e f
drop L
print dropped
