open Arinc
open Procedure

let read input =
  let names = Hashtbl.create 80000 and sites = Hashtbl.create 5000 in
  let rec loop () =
    match input_line input with
    | exception End_of_file -> ()
    | line ->
        let n = String.length line in
        if n <> 132 && not (n = 133 && line.[132] = '\r') then failwith "invalid CIFP row width";
        if line.[0] = 'S' then (
          waypoint names line;
          if line.[4] = 'P' && line.[5] = ' ' then collect sites line);
        loop ()
  in
  loop ();
  let names = Hashtbl.to_seq names |> List.of_seq |> List.sort compare in
  names, finals sites

(* Assign pool indices in sorted traversal order, never hash iteration order.
   Big-endian words match output_binary_int and the Qt reader. *)
let write out (names, routes) =
  if names = [] || routes = [] then failwith "empty navigation product";
  let indices = Hashtbl.create 80000 and points = Buffer.create 65536 in
  let index p =
    match Hashtbl.find_opt indices p with
    | Some i -> i
    | None ->
        let i = Hashtbl.length indices in
        Hashtbl.add indices p i;
        Buffer.add_int32_be points (Int32.of_int p.lon);
        Buffer.add_int32_be points (Int32.of_int p.lat);
        i
  in
  let word = output_binary_int out in
  let text width s =
    output_string out s;
    output_string out (String.make (width - String.length s) '\000')
  in
  output_string out "RNAV";
  word 1;
  word (List.length names);
  word (List.length routes);
  List.iter (fun (name, entry) ->
    text 5 name;
    match entry with Fix p | Navaid p | Localizer p -> word (index p)) names;
  List.iter (fun f ->
    text 4 f.site;
    text 6 f.id;
    text 3 f.runway;
    word (List.length f.path);
    List.iter (fun v ->
      word (index v.position);
      let low, high = match v.altitude.limits with
        | Unrestricted -> 0, 0
        | At n -> n, n
        | Above n -> n, 0
        | Below n -> 0, n
        | Between (low, high) -> low, high
      in
      word low;
      word high;
      word (Option.value ~default:(-2147483648) v.altitude.reference);
      match v.inbound with
      | Initial | Straight -> word 0
      | RF { center; clockwise; radius } ->
          word (if clockwise then radius else -radius);
          word (index center)) f.path) routes;
  Buffer.output_buffer out points;
  word (Hashtbl.length indices);
  Printf.eprintf "%d names, %d finals, %d unique points\n"
    (List.length names) (List.length routes) (Hashtbl.length indices)
