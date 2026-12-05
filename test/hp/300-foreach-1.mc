# TEST:SKIP: not implemented yet

# TEST:EXPECT: text:a
# TEST:EXPECT: text:b
# TEST:EXPECT: text:c

<? L = (( list )) ; + L a b c ?>
<?foreach token $L ?> text:<$token><?>
