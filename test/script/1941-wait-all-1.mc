# TEST:EXPECT: c1 3
# TEST:EXPECT: c2 0
# wait with no argument returns as soon as a job returns non-zero; with all
# jobs returning zero it returns 0
bg sh exit 3
bg sleep 1
print c1 (( wait ))
bg true
print c2 (( wait ))
