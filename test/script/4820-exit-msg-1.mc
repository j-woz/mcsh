# TEST:FAIL: exit 1 stops the script with a message
print before
exit 1 "bye %s %i" x 7
print after
