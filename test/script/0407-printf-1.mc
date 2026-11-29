# TEST:EXPECT: value: 42
# TEST:EXPECT: ok done 3
# TEST:EXPECT: 4-x
# TEST:EXPECT: 100%
# printf/sprintf/% take printf conversions; % is the short form of sprintf
s=(( % "value: %i" 42 ))
print $s
printf "ok %s %i\n" done 3
print (( sprintf "%d-%s" 4 x ))
print (( % "100%%" ))
