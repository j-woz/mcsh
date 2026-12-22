#!/usr/bin/env mcsh

# Create some files under data/ and make a random number of numbered
# backups of each.  MCSH port of mk-baks.sh.

# $this is the directory containing this script (cf. zsh ${0:h:A}).
cd $this
cd data

= files (( list ))
+ $files f g h

foreach f $files {
  = A (( list ))
  + $A (( ! ls (( + $f "*" )) ))
  print $A
}
