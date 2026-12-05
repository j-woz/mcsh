# TEST:EXPECT: before
# TEST:EXPECT: after
# TEST:NOEXPECT: never
# <?while EXPR ?> ... <?end?>: a false condition outputs nothing
before
<?while $ 1 == 2 ?>never<?end?>
after
