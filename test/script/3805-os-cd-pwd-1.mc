# TEST:EXPECT: test/script
# After cd, $PWD is the new directory (not the one at startup)
cd test/script
print (( os pwd ))
print $PWD
