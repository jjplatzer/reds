let () =
  let data = Navigation.Database.read stdin in
  Navigation.Database.write stdout data;
  flush stdout
