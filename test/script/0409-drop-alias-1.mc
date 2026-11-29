# TEST:EXPECT: dropped
# - NAME is drop NAME: no leak for a list or table
L=(( list ))
+ $L a b
T=(( table ))
+ $T k v
- L
- T
print dropped
