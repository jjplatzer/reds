open Arinc

(* Section and ICAO region are part of a reference. A terminal waypoint
   belongs to one airport even when the same name occurs elsewhere. *)
let key site kind region name =
  let owner = match kind with "PC" | "PG" | "PN" -> site | _ -> "" in
  owner, kind, region, name

let register points site kind region name position =
  let k = key site kind region name in
  match Hashtbl.find_opt points k with
  | None -> Hashtbl.add points k (Resolved position)
  | Some (Resolved p) when p <> position -> Hashtbl.replace points k (Unresolved name)
  | _ -> ()

let resolve points site kind region name =
  match Hashtbl.find_opt points (key site kind region name) with
  | Some r -> r
  | None -> Unresolved name

let collect_point points row =
  let site = field row 6 4 in
  let add kind name region p =
    Option.iter (register points site kind region name) p
  in
  let section = String.sub row 4 2 in
  let name = field row 13 5 and region = field row 19 2 in
  match section, row.[12] with
  | "P ", 'A' -> add "PA" site (field row 10 2) (point row 32)
  | "P ", 'C' -> add "PC" name region (point row 32)
  | "P ", 'G' -> add "PG" name (field row 10 2) (point row 32)
  | ("EA" | "PN" | "DB"), _ -> add section name region (point row 32)
  | "D ", _ ->
      let dme = point row 55 and alias = field row 51 4 in
      add section name region (if row.[32] = ' ' then dme else point row 32);
      if alias <> "" && alias <> name then add section alias region dme
  | _ -> ()

type kind = Arrival | Approach
type branch = { kind : kind; id : string; route : char; transition : string }

let read input =
  let points = Hashtbl.create 80000 and branches = Hashtbl.create 40000 in
  let rec loop () =
    match input_line input with
    | exception End_of_file -> ()
    | row ->
        if String.length row <> 132 && not (String.length row = 133 && row.[132] = '\r')
        then failwith "invalid CIFP row width";
        if row.[0] = 'S' then (
          match String.sub row 4 2, row.[12] with
          | "P ", ('E' | 'F') when primary row.[38] ->
              let kind = if row.[12] = 'E' then Arrival else Approach in
              let branch = { kind; id = field row 13 6; route = row.[19];
                             transition = field row 20 5 } in
              let k = field row 6 4, branch in
              let rows = Option.value ~default:[] (Hashtbl.find_opt branches k) in
              Hashtbl.replace branches k (row :: rows)
          | _ when primary row.[21] -> collect_point points row
          | _ -> ());
        loop ()
  in
  loop ();
  points, Hashtbl.to_seq branches |> List.of_seq |> List.sort compare

let altitude = function
  | "" -> -2147483648
  | s when s.[0] = '-' -> -(number (String.sub s 1 (String.length s - 1)))
  | s -> feet s

(* Airport offsets permit binary search without materializing nationwide legs. *)
let write out (points, branches) =
  let directory = Buffer.create 32768 and paths = Buffer.create 4194304 in
  let pool = Buffer.create 262144 and indices = Hashtbl.create 40000 in
  let word b n = Buffer.add_int32_be b (Int32.of_int n) in
  let text b width s =
    Buffer.add_string b s;
    Buffer.add_string b (String.make (width - String.length s) '\000')
  in
  let resolved = ref 0 and missing = ref 0 in
  let reference site name region kind =
    match resolve points site kind region name with
    | Unresolved _ -> if name <> "" then (incr missing; Printf.eprintf "missing %s %s %s %s\n" site name region kind); word paths (-1)
    | Resolved p ->
        incr resolved;
        let i = match Hashtbl.find_opt indices p with
          | Some i -> i
          | None ->
              let i = Hashtbl.length indices in
              Hashtbl.add indices p i;
              word pool p.lon; word pool p.lat; i
        in word paths i
  in
  let last = ref "" in
  List.iter (fun ((site, branch), rows) ->
    if site = "" || branch.id = "" then failwith "missing procedure identifier";
    if site <> !last then (
      text directory 4 site; word directory (Buffer.length paths); last := site);
    let byte = Buffer.add_char paths and short = Buffer.add_uint16_be paths in
    byte (match branch.kind with Arrival -> 'E' | Approach -> 'F');
    text paths 6 branch.id; byte branch.route; text paths 5 branch.transition;
    if List.length rows > 999 then failwith "oversized branch";
    short (List.length rows);
    let previous = ref (-1) in
    List.iter (fun row ->
      let seq = number (field row 26 3) in
      if seq <= !previous then failwith ("unordered leg in " ^ site ^ " " ^ branch.id);
      previous := seq; short seq;
      let name = field row 29 5 and path = String.sub row 47 2 in
      text paths 5 name;
      reference site name (field row 34 2) (String.sub row 36 2);
      Buffer.add_string paths path;
      Buffer.add_substring paths row 39 4;
      byte row.[82];
      word paths (altitude (field row 84 5)); word paths (altitude (field row 89 5));
      short (match field row 99 3 with "" -> 0 | s -> number s);
      byte row.[117]; byte row.[43];
      if path = "RF" then (
        word paths (number (field row 56 6));
        reference site (field row 106 5) (field row 112 2) (String.sub row 114 2))
    ) (List.rev rows)
  ) branches;
  if Buffer.length directory = 0 || Buffer.length pool = 0 then failwith "empty procedure product";
  output_string out "PROC"; output_binary_int out 1;
  output_binary_int out (Buffer.length directory / 8);
  output_binary_int out (Buffer.length paths);
  List.iter (Buffer.output_buffer out) [directory; paths; pool];
  Printf.eprintf "%d airports, %d branches, %d resolved, %d unresolved references\n"
    (Buffer.length directory / 8) (List.length branches) !resolved !missing
