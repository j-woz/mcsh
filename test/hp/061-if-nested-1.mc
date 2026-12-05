# TEST:EXPECT: inner-yes
# TEST:NOEXPECT: inner-no
<?if $ 1 == 1 ?>outer<?if $ 1 == 2 ?>inner-no<?else?>inner-yes<?end?><?end?>
