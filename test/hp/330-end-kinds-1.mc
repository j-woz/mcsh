# TEST:EXPECT: [a]
# TEST:EXPECT: [b]
# TEST:EXPECT: done
# Each block may be closed with <?>, <?end?> or <?end KIND?>; loops nest with if
<?foreach t in split a,b , ?><?if $ 1 == 1 ?>[<$t>]<?else?>no<?end if?>
<?end foreach?><?if $ 1 == 1 ?>x<?end?>
done
