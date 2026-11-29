# TEST:EXPECT: dropped
# Dropping a whole table releases its keys and values: no leak
T=(( table ))
+ $T k1 1
+ $T k2 two
+ $T k3 (( list ))
drop T
print dropped
