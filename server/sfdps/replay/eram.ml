(* Read a bounded set of recorder parts in receipt order. The source clock
   orders state changes, while positionTime dates the surveillance fix. *)
type node =
  | Element of string * Xmlm.attribute list * node list
  | Data of string

let xml body =
  let input = Xmlm.make_input ~strip:true (`String (0, body)) in
  let el ((_, name), attrs) children = Element (name, attrs, children) in
  let _, root = Xmlm.input_doc_tree ~el ~data:(fun s -> Data s) input in
  if not (Xmlm.eoi input) then failwith "trailing XML";
  root

let children name = function
  | Data _ -> []
  | Element (_, _, nodes) ->
      List.filter (function Element (n, _, _) -> n = name | _ -> false) nodes

let rec path node = function
  | [] -> Some node
  | n :: rest ->
      Option.bind (List.nth_opt (children n node) 0) (fun v -> path v rest)

let attr key = function
  | Element (_, attrs, _) -> List.assoc_opt ("", key) attrs
  | Data _ -> None

let text = function
  | Element (_, _, [ Data s ]) -> Some (String.trim s)
  | _ -> None

let field node names get = Option.bind (path node names) get
let string s = `String s
let optional f = function None -> `Null | Some v -> f v
let str = optional string

let time s =
  match Ptime.of_rfc3339 s with
  | Ok (t, _, _) -> t
  | Error _ -> failwith ("invalid timestamp " ^ s)

let unit_id node name =
  match field node [ name ] (attr "unitIdentifier") with
  | None -> None
  | Some id ->
      let sector = field node [ name ] (attr "sectorIdentifier") in
      Some (`Assoc [ ("facility", string id); ("sector", str sector) ])

let quantity node names uom =
  match path node names with
  | Some n when attr "uom" n = Some uom -> (
      let v = Option.bind (text n) float_of_string_opt in
      match v with Some x when Float.is_finite x -> `Float x | _ -> `Null)
  | _ -> `Null

let position flight =
  match path flight [ "enRoute"; "position" ] with
  | None -> None
  | Some p -> (
      let coords = field p [ "position"; "location"; "pos" ] text in
      match (attr "positionTime" p, coords) with
      | Some at, Some xy -> (
          let parts = String.split_on_char ' ' xy |> List.filter (( <> ) "") in
          match List.map float_of_string_opt parts with
          | [ Some lat; Some lon ]
            when abs_float lat <= 90. && abs_float lon <= 180. ->
              Some
                ( time at,
                  `Assoc
                    [
                      ("at", string at);
                      ("lat", `Float lat);
                      ("lon", `Float lon);
                      ("source", str (attr "reportSource" p));
                      ("altitudeFt", quantity p [ "altitude" ] "FEET");
                      ( "speedKt",
                        quantity p [ "actualSpeed"; "surveillance" ] "KNOTS" );
                    ] )
          | _ -> None)
      | _ -> None)

(* Keep the two source centers' views separate during interfacility transfers.
   A callsign alone cannot disambiguate a reused flight number. *)
type state = {
  mutable route : string option;
  mutable route_at : Ptime.t option;
  mutable origin : string option;
  mutable destination : string option;
  mutable callsign : string option;
  mutable fix : Yojson.Safe.t;
  mutable fix_at : Ptime.t option;
  mutable owner : Yojson.Safe.t option;
  mutable owner_at : Ptime.t option;
  mutable pending : Yojson.Safe.t option;
  mutable handoff_at : Ptime.t option;
  mutable interim : Yojson.Safe.t;
  mutable interim_at : Ptime.t option;
  mutable closed : Ptime.t option;
  mutable latest : Ptime.t option;
}

let empty () =
  {
    route = None;
    route_at = None;
    origin = None;
    destination = None;
    callsign = None;
    fix = `Null;
    fix_at = None;
    owner = None;
    owner_at = None;
    pending = None;
    handoff_at = None;
    interim = `Null;
    interim_at = None;
    closed = None;
    latest = None;
  }

let newer at = function None -> true | Some t -> Ptime.is_later at ~than:t

let set_owner s at = function
  | Some _ as owner when newer at s.owner_at ->
      s.owner <- owner;
      s.owner_at <- Some at
  | _ -> ()

let handoff s at flight =
  match path flight [ "enRoute"; "boundaryCrossings"; "handoff" ] with
  | Some h when newer at s.handoff_at ->
      let receiver = unit_id h "receivingUnit" in
      let sender =
        match unit_id h "transferringUnit" with
        | None -> unit_id flight "controllingUnit"
        | some -> some
      in
      let accepting = unit_id h "acceptingUnit" in
      let event = attr "event" h in
      (match event with
      | Some ("INITIATION" | "UPDATE") ->
          set_owner s at sender;
          s.pending <- receiver
      | Some ("ACCEPTANCE" | "TAKE_CONTROL") ->
          set_owner s at (if accepting = None then receiver else accepting);
          s.pending <- None
      | Some ("RETRACTION" | "FAILURE") -> s.pending <- None
      | _ -> failwith "unknown handoff event");
      s.handoff_at <- Some at;
      Some
        (`Assoc
           [
             ("event", str event);
             ("from", optional Fun.id sender);
             ("to", optional Fun.id receiver);
             ("acceptedBy", optional Fun.id accepting);
           ])
  | _ -> None

let update s flight source at =
  if not (newer at s.closed) then None
  else
    match source with
    | ("FH" | "AH" | "HU") when newer at s.route_at ->
        s.route_at <- Some at;
        Option.iter
          (fun r -> s.route <- Some r)
          (field flight [ "agreed"; "route" ] (attr "nasRouteText"));
        Some `Null
    | "TH" -> (
        match position flight with
        | Some (t, fix) when newer t s.fix_at && newer t s.closed ->
            s.fix <- fix;
            s.fix_at <- Some t;
            set_owner s at (unit_id flight "controllingUnit");
            Some `Null
        | _ -> None)
    | "OH" -> handoff s at flight
    | "LH" when newer at s.interim_at ->
        s.interim <- quantity flight [ "interimAltitude" ] "FEET";
        s.interim_at <- Some at;
        Some `Null
    | "RH" when newer at s.fix_at ->
        s.fix <- `Null;
        s.fix_at <- Some at;
        Some `Null
    | ("CL" | "HV") when newer at s.latest ->
        s.closed <- Some at;
        s.fix <- `Null;
        s.owner <- None;
        s.pending <- None;
        s.interim <- `Null;
        s.route <- None;
        s.origin <- None;
        s.destination <- None;
        Some `Null
    | _ -> None

let process states ~center row emit =
  let open Yojson.Safe.Util in
  let get k = member k row |> to_string in
  if get "facility" = center && get "queue" = "FIXM" then
    let headers = member "headers" row in
    let body =
      match get "encoding" with
      | "text" -> get "body"
      | "base64" -> Base64.decode_exn (get "body")
      | _ -> failwith "unknown encoding"
    in
    let root = xml body in
    let apply flight =
      match
        ( field flight [ "gufi" ] text,
          attr "timestamp" flight,
          attr "source" flight )
      with
      | Some id, Some stamp, Some source
        when id <> "" && attr "centre" flight = Some center -> (
          let at = time stamp in
          let s =
            match Hashtbl.find_opt states (center, id) with
            | Some current -> current
            | None -> empty ()
          in
          match update s flight source at with
          | None -> ()
          | Some event ->
              Hashtbl.replace states (center, id) s;
              if newer at s.latest then (
                s.latest <- Some at;
                Option.iter
                  (fun v -> s.origin <- Some v)
                  (field flight [ "departure" ] (attr "departurePoint"));
                Option.iter
                  (fun v -> s.destination <- Some v)
                  (field flight [ "arrival" ] (attr "arrivalPoint"));
                Option.iter
                  (fun c -> s.callsign <- Some c)
                  (field flight [ "flightIdentification" ]
                     (attr "aircraftIdentification")));
              emit
                (`Assoc
                   [
                     ("receivedAt", string (get "receivedAt"));
                     ("at", string stamp);
                     ("center", string center);
                     ("gufi", string id);
                     ("callsign", str s.callsign);
                     ("source", string source);
                     ("authoritative", member "FDPS_Authoritative" headers);
                     ("origin", str s.origin);
                     ("destination", str s.destination);
                     ("route", str s.route);
                     ("position", s.fix);
                     ("controller", optional Fun.id s.owner);
                     ("pending", optional Fun.id s.pending);
                     ("handoff", event);
                     ("interimAltitudeFt", s.interim);
                   ]))
      | _ -> ()
    in
    match root with
    | Element ("MessageCollection", _, _) ->
        List.iter
          (fun m -> List.iter apply (children "flight" m))
          (children "message" root)
    | _ -> failwith "expected a FIXM MessageCollection"
