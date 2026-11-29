# TEST:FAIL
# TEST:EXPECT: syntax error
# The left side of an assignment must be a bare name, not an expression
print (( $ x + 1 = 3 ))
