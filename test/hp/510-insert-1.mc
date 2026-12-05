# TEST:EXPECT: raw <?eval $ 1 + 1 ?> and <$PWD>
# TEST:EXPECT: # not a comment
# TEST:EXPECT: last
# <?insert FILE ?> copies the file as it is: its tags are not processed
before
<?insert test/hp/510-insert-part.txt ?>
after
