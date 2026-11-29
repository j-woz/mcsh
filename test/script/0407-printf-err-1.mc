# TEST:FAIL
# TEST:EXPECT: needs an int
# %i needs an int argument; a string is an error
print (( % "%i" "x" ))
