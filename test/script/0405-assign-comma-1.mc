# TEST:EXPECT: 4
# TEST:EXPECT: x 4
# An assignment in calc mode, with a parenthesised comma sequence as
# its value (as in C): x is 4, and the expression's value is also 4.
print (( $ x = ( 2, 4 ) ))
print x $x
