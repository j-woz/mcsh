# TEST:SKIP: not yet implemented
# TEST:ENV: X=4
# TEST:EXPECT: WORKS
# TEST:EXPECT: JKL
# TEST:NOEXPECT: MNO
hello
<? print WORKS ?>
<?if $ $X == 4 ?>JKL<?>
<?if $ $X == 4 ?>MNO<?>
bye
