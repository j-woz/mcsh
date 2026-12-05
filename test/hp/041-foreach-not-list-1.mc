# TEST:FAIL
# TEST:EXPECT: ERROR:
# <?foreach ...?> needs a list, and an error ends the output
<?foreach x in 5 ?>a<?end?>
