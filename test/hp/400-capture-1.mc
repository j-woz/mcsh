# TEST:EXPECT: a hi
# TEST:EXPECT: there
# <! CMD > and <?capture CMD ?> insert what the ! builtin prints
a <!echo hi> b
<?capture echo there ?>
