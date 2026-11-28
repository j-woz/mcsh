# TEST:EXPECT: 14
# TEST:EXPECT: 4
# TEST:EXPECT: 15
# The comma operator, as in C: left to right, the value is the last
print (( $ 2+3 , 5+9 ))
print (( $ 2, 3, 4 ))
print (( $ (2+3, 5+9) + 1 ))
