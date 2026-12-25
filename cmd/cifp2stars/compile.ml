open Navigation

let () =
  (match Array.to_list Sys.argv with
   | [_] -> Database.write stdout (Database.read stdin)
   | [_; "procedures"] -> Terminal.write stdout (Terminal.read stdin)
   | _ -> invalid_arg "usage: compile.exe [procedures]");
  flush stdout
