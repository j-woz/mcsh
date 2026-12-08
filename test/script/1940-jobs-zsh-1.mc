# TEST:EXPECT: c1 1
# TEST:EXPECT: c2 0
# TEST:EXPECT: c3 7
# wait returns the job's exit code; %N is the pid of job N; a waited job is
# removed, so its number can be reused
bg false
bg true
bg sh exit 7
print c1 (( wait %1 ))
print c2 (( wait %2 ))
print c3 (( wait %3 ))
bg true
print c4 (( wait %1 ))
