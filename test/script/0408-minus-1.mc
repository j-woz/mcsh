# TEST:EXPECT: L a c d 3
# TEST:EXPECT: D 1 2
# - deletes a list item by index, or a table item by key
L=(( list ))
+ $L a b c d
- $L 1
print L $L[0] $L[1] $L[2] $#L
D=(( table ))
+ $D key1 1
+ $D key2 2
- $D key1
print D $#D $D[key2]
