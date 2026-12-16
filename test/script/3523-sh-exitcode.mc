# sh stores the exit code of its command for $?
sh "exit 3"
print CODE $?
sh "exit 0"
print CODE $?
