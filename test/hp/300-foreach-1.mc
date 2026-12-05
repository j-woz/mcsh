# TEST:EXPECT: text:a
# TEST:EXPECT: text:b
# TEST:EXPECT: text:c
# <?foreach NAME in EXPR ?> ... <?end?>: EXPR is a list; NAME is set for each item
<?foreach token in split a,b,c , ?>text:<$token>
<?end?>
