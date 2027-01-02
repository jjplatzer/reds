open Arinc

type airport = {
  points : (string, point) Hashtbl.t;
  elevations : (string, int) Hashtbl.t;
  routes : (string, string list) Hashtbl.t;
}

type leg = Initial | Straight | RF of { center : point; clockwise : bool; radius : int }
type vertex = { position : point; altitude : altitude_constraint; inbound : leg }
type final = { site : string; id : string; runway : string; path : vertex list }

let airport () =
  { points = Hashtbl.create 32; elevations = Hashtbl.create 4; routes = Hashtbl.create 8 }

let collect sites row =
  let site () =
    let key = field row 6 4 in
    match Hashtbl.find_opt sites key with
    | Some a -> a
    | None -> let a = airport () in Hashtbl.add sites key a; a
  in
  match row.[12] with
  | 'F' when primary row.[38] && field row 20 5 = "" ->
      let a = site () and id = field row 13 6 in
      let previous = Option.value ~default:[] (Hashtbl.find_opt a.routes id) in
      Hashtbl.replace a.routes id (row :: previous)
  | ('C' | 'G') when primary row.[21] ->
      Option.iter (fun p ->
        let a = site () and name = field row 13 5 in
        Hashtbl.replace a.points name p;
        if row.[12] = 'G' then
          Option.iter (Hashtbl.replace a.elevations name) (int_of_string_opt (field row 66 5)))
        (point row 32)
  | _ -> ()

(* Never fall back to a nationwide namesake for an airport-local fix. *)
let resolve a name =
  match Hashtbl.find_opt a.points name with
  | Some p -> Resolved p
  | None -> Unresolved name

let required = function Resolved p -> p | Unresolved _ -> raise Exit

let project origin cosine p =
  ((degrees p.lon -. degrees origin.lon) *. 60. *. cosine,
   (degrees p.lat -. degrees origin.lat) *. 60.)

let leg a from dest row =
  match field row 47 2 with
  | "TF" | "CF" ->
      let cosine = cos ((degrees from.lat +. degrees dest.lat) *. Float.pi /. 360.) in
      let x, y = project from cosine dest in
      let length = hypot x y in
      if length < 0.05 then raise Exit;
      Straight, length
  | "RF" ->
      let center = required (resolve a (field row 106 5)) in
      let clockwise = match row.[43] with 'R' -> true | 'L' -> false | _ -> raise Exit in
      let radius = number (field row 56 6) in
      let r = float radius /. 1000. and cosine = cos (degrees center.lat *. Float.pi /. 180.) in
      if radius < 100 || radius > 100000 || abs_float cosine < 0.01 then raise Exit;
      let angle p =
        let x, y = project center cosine p in
        if abs_float (hypot x y -. r) > 0.10 then raise Exit;
        atan2 y x
      in
      let start = angle from and finish = angle dest and turn = 2. *. Float.pi in
      let sweep = mod_float ((if clockwise then start -. finish else finish -. start) +. turn) turn in
      if sweep <= 0.01 || sweep > Float.pi then raise Exit;
      RF { center; clockwise; radius }, r *. sweep
  | _ -> raise Exit

(* Exit rejects this route only. Stop at the threshold before missed approach legs. *)
let decode site a id rows =
  let rec walk path along initial = function
    | [] -> None
    | row :: rest ->
        let first = path = [] in
        let height = try feet (field row 84 5) with Exit -> 0 in
        if first && (row.[42] <> 'F' || height = 0) then walk path along initial rest
        else
          let name = field row 29 5 in
          let position = required (resolve a name) and altitude = constraints row in
          let inbound, length = match path with
            | [] -> Initial, 0.
            | last :: _ -> leg a last.position position row
          in
          let along = along +. length in
          let vertex reference = { position; inbound; altitude = { altitude with reference } } in
          if String.starts_with ~prefix:"RW" name then (
            let elevation = Hashtbl.find a.elevations name in
            if first || initial <= elevation + 200 || along < 0.5 then raise Exit;
            let runway = String.sub name 2 (String.length name - 2) in
            Some { site; id; runway; path = List.rev (vertex (Some elevation) :: path) })
          else if first then walk [vertex (Some height)] along height rest
          else walk (vertex altitude.reference :: path) along initial rest
  in
  try walk [] 0. 0 rows with Exit | Not_found -> None

let finals sites =
  Hashtbl.fold (fun site a acc ->
    Hashtbl.fold (fun id rows acc ->
      match decode site a id (List.rev rows) with None -> acc | Some f -> f :: acc)
      a.routes acc) sites []
  |> List.sort (fun a b -> compare (a.site, a.runway, a.id) (b.site, b.runway, b.id))
