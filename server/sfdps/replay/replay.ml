let () =
  if Array.length Sys.argv <> 2 then (
    prerr_endline "usage: replay CENTER < recorder.jsonl";
    exit 2);
  let center = String.uppercase_ascii Sys.argv.(1) in
  let states = Hashtbl.create 256 in
  let line = ref 0 in
  let emit value = print_endline (Yojson.Safe.to_string value) in
  try
    while true do
      let data = read_line () in
      incr line;
      Eram.process states ~center (Yojson.Safe.from_string data) emit
    done
  with
  | End_of_file -> ()
  | exn ->
      Printf.eprintf "archive line %d: %s\n" !line (Printexc.to_string exn);
      exit 1
