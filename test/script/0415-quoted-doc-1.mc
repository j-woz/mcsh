# A quoted string may carry documentation; "@{" inside quotes is text
function f@{doc of f} { x:int P=""@{empty by default} } {
  print $x [ $P ]
}
print "lit@{notdoc}"
? f
