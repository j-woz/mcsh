# TEST:EXPECT: test/script
# After os cd, $PWD is the new directory (not the one at startup)
os cd test/script
print (( os pwd ))
print $PWD
