#!/usr/bin/env mcsh

# MCSH APPS RMBAKS

signature DIR=.@{directory in which to run}              \
          PATTERN=""@{optional, prefix pattern to match} \
          -H "removes numbered backups"

# print DIR: $DIR
cd $DIR
# list of actual filenames
files=(( list * ))

# map from basenames to list of existing indices for that base
# e.g., map[file.txt] -> [1,2,3]
map=(( table ))

# PATTERN is a prefix: anchor it to the start of the name
re=(( + "^" $PATTERN ))

foreach file $files {
  # Only files whose names start with PATTERN are thinned
  # (^ matches all names when PATTERN is empty)
  if { $ $file/$re } { } or { continue }
  # print file: $file
  # Only numbered backups: a tilde, one or more digits, a trailing tilde
  # at end of name (e.g. foo.~12~).  Uses POSIX basic regex, so the
  # one-or-more is [0-9][0-9]* rather than [0-9]+.
  if { $ $file/~[0-9][0-9]*~$ } {
    # print rmbaks MATCH
    i=(( find $file ~ ))
    # print i: $i
    base=$file[0:$i]
    $ j = $i + 1
    # print rmbaks j: $j
    $ n = $#file - 1
    # print n: $n
    $ c = $file[$j:$n]
    # print n: $n
    # print rmbaks index: $c
    # print test $+map[$file]
    if { $ $+map[$base] } {
      # print rmbaks found
      L=$map[$base]
      + $L (( as int $c ))
      # print $L
    } or {
      # print rmbaks not found
      L=(( list (( as int $c )) ))
      + $map $base $L
    }
  }
  # print _______________
}

# print size: $#map

bases=$@map

# print bases: $bases

foreach b $bases {
  # print rmbaks b: $b
  L=$map[$b]
  # A lone backup is left alone: nothing to thin or renumber.  This also
  # avoids the k-$last == 0 divide in the renumber branch for the first
  # element.
  if { $ $#L > 1 } {
    sort $L
    # print $L
    last=0
    # print last $last
    for { i=0 } { $ $i < $#L } { ++ i } {
      # print i is $i
      k=$L[$i]
      # print k is $k
      if { $ $random % 2 == 0 } {
        # print delete $k
        f=(( + $b ~ $k ~ ))
        print rm $f
        os    rm $f
      } or {
        # Only renumber when $k > $last (last starts at 0).
        # When they are equal (the first element at ~0~ (which is not GNU))
        # $k - $last is 0, which would divide by zero;
        # just leave that backup in place.
        if { $ $k > $last } {
          $ new = $k - ( $random % ( $k - $last ) )
          # print new is $new
          if { $ $new != $k } {
            f0=(( + $b ~ $k ~ ))
            f1=(( + $b ~ $new ~ ))
            print mv $f0 $f1
            os    mv $f0 $f1
          }
          last=$new
        } or {
          last=$k
        }
      }
    }
  }
}
# print $PWD
# print $files
