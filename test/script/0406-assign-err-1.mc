# TEST:FAIL
# TEST:EXPECT: syntax error
# The left side of an assignment in calc mode must be a bare name
print (( $ 1 + x = 3 ))
