(* Keep decimal DDDMMSSss components intact until projection. *)
type point = { lon : int; lat : int }
type waypoint = Fix of point | Navaid of point | Localizer of point
type reference = Resolved of point | Unresolved of string
type altitude = Unrestricted | At of int | Above of int | Below of int | Between of int * int
type altitude_constraint = { limits : altitude; reference : int option }

let field row i n = String.trim (String.sub row i n)
let primary = function '0' | '1' -> true | _ -> false
let decimal s = s <> "" && String.for_all (function '0' .. '9' -> true | _ -> false) s
let number s = if decimal s then int_of_string s else raise Exit

let coordinate row i width positive negative limit =
  let v = number (String.sub row (i + 1) width) in
  if v > limit * 1000000 || v / 10000 mod 100 >= 60 || v mod 10000 >= 6000 then raise Exit;
  match row.[i] with
  | c when c = positive -> v
  | c when c = negative -> -v
  | _ -> raise Exit

let point row i =
  try Some { lat = coordinate row i 8 'N' 'S' 90;
             lon = coordinate row (i + 9) 9 'E' 'W' 180 }
  with Exit -> None

let degrees v =
  let n = abs v in
  let d = float (n / 1000000) +. float (n / 10000 mod 100) /. 60.
          +. float (n mod 10000) /. 360000. in
  if v < 0 then -.d else d

let register table name entry =
  match Hashtbl.find_opt table name, entry with
  | Some (Navaid _ | Localizer _), (Fix _ | Localizer _) -> ()
  | _ -> Hashtbl.replace table name entry

let waypoint table row =
  match row.[4], row.[5], row.[12] with
  | 'E', 'A', _ | ('P' | 'H'), _, 'C' ->
      Option.iter (fun p -> register table (field row 13 5) (Fix p)) (point row 32)
  | 'D', (' ' | 'B'), _ when primary row.[21] ->
      let name = field row 13 4 and alias = field row 51 4 in
      if String.length name >= 3 then (
        let dme = point row 55 in
        let main = if row.[32] = ' ' then dme else point row 32 in
        Option.iter (fun p -> register table name (Navaid p)) main;
        if alias <> "" && alias <> name then
          Option.iter (fun p -> register table alias (Navaid p)) dme)
  | 'P', _, 'I' when primary row.[21] ->
      let name = field row 13 4 in
      if name <> "" then Option.iter (fun p -> register table name (Localizer p)) (point row 32)
  | _ -> ()

let feet = function
  | "" -> 0
  | s when String.starts_with ~prefix:"FL" s -> number (String.sub s 2 (String.length s - 2)) * 100
  | s -> number s

let constraints row =
  let a = feet (field row 84 5) and b = feet (field row 89 5) in
  if a = 0 && b = 0 then { limits = Unrestricted; reference = None }
  else if a = 0 then raise Exit
  else
    let glide = Some (if b > 0 then b else a) in
    match row.[82] with
    | ' ' -> { limits = At a; reference = Some a }
    | 'G' | 'I' | 'X' -> { limits = At a; reference = glide }
    | 'H' | 'J' | 'V' -> { limits = Above a; reference = glide }
    | '+' -> { limits = Above a; reference = Some a }
    | '-' -> { limits = Below a; reference = Some a }
    | 'B' when b > 0 && b <= a -> { limits = Between (b, a); reference = Some b }
    | _ -> raise Exit
