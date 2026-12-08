# os with no subcommand, or an unknown one, raises an exception
try { os } catch { print no-subcommand }
try { os nosuch } catch { print unknown-subcommand }
print done
