# TEST:EXPECT: x 5 y
# TEST:EXPECT: 13
# <?eval EXPR ?> and <?= EXPR ?> insert the value of the MCSH expression
x <?eval $ 2 + 3 ?> y
<?= $ 6 + 7 ?>
