# A quoted string may carry documentation; "@{" inside quotes is text
function f@{doc of f} { P=""@{empty by default} } {
  print [ $P ]
}
print "lit@{notdoc}"
? f
