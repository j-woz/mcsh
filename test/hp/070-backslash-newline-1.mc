# TEST:EXPECT: aaabbb  ccc
# TEST:EXPECT: ddd
# A backslash at the end of a line joins it to the next line
# (the preprocessor line continuation, as in MCSH scripts)
aaa<?if $ 1 == 1 ?>bbb<?end?>\
ccc
ddd
