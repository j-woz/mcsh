
# TEST:SKIP
# TEST:ENV:    X=9
# TEST:EXPECT: 1239456

s = "123<$X>456"
t = (( hyper $s ))
print $t
