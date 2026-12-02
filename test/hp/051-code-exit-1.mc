# TEST:EXPECT: before
# TEST:EXPECT: after
# exit in <?code runs in a subshell: it does not end mchp
before
<?code exit 3 ?>
after
