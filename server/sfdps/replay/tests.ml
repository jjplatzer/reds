open Yojson.Safe.Util

let flight ?(center = "ZLA") ?(id = "one") source second data =
  Printf.sprintf
    {|<message><flight centre="%s" source="%s" timestamp="2027-01-02T09:49:%02dZ">
    <flightIdentification aircraftIdentification="TEST1"/><gufi>%s</gufi>%s
    </flight></message>|}
    center source second id data

let track ?center ?id second position_time =
  flight ?center ?id "TH" second
    (Printf.sprintf
       {|
    <controllingUnit unitIdentifier="ZLA" sectorIdentifier="16"/>
    <enRoute><position positionTime="2027-01-02T09:49:%02dZ" reportSource="SURVEILLANCE">
      <actualSpeed><surveillance uom="KNOTS">382</surveillance></actualSpeed>
      <altitude uom="FEET">17600</altitude>
      <position><location><pos>33.67 -118.14</pos></location></position>
      <targetPosition><pos>34 -119</pos></targetPosition>
    </position></enRoute>|}
       position_time)

let handoff event second =
  flight "OH" second
    (Printf.sprintf
       {|
    <enRoute><boundaryCrossings><handoff event="%s">
    <transferringUnit unitIdentifier="ZLA" sectorIdentifier="16"/>
    <receivingUnit unitIdentifier="ZLA" sectorIdentifier="08"/>
    </handoff></boundaryCrossings></enRoute>|}
       event)

let () =
  let states = Hashtbl.create 8 in
  let send ?(binary = false) data =
    let xml =
      {|<n:MessageCollection xmlns:n="http://www.faa.aero/nas/3.0">|} ^ data
      ^ "</n:MessageCollection>"
    in
    let row =
      `Assoc
        [
          ("facility", `String "ZLA");
          ("queue", `String "FIXM");
          ("headers", `Assoc [ ("FDPS_Authoritative", `String "true") ]);
          ("receivedAt", `String "2027-01-02T09:50:00Z");
          ("encoding", `String (if binary then "base64" else "text"));
          ("body", `String (if binary then Base64.encode_string xml else xml));
        ]
    in
    let rows = ref [] in
    Eram.process states ~center:"ZLA" row (fun r -> rows := r :: !rows);
    List.rev !rows
  in
  let sector key row = row |> member key |> member "sector" |> to_string in
  let plan =
    flight "FH" 1
      {|<agreed><route nasRouteText="KLAX..KPHX"/></agreed>
      <departure departurePoint="KLAX"/><arrival arrivalPoint="KPHX"/>|}
  in
  ignore (send plan);
  let result =
    send ~binary:true
      (track 2 1 ^ track ~id:"two" 2 1 ^ track ~center:"ZAB" 2 1
     ^ track ~id:"" 2 1)
  in
  assert (List.length result = 2);
  assert (member "route" (List.hd result) = `String "KLAX..KPHX");
  assert (member "route" (List.nth result 1) = `Null);
  let fix = member "position" (List.hd result) in
  assert (member "lon" fix = `Float (-118.14));
  assert (member "altitudeFt" fix = `Float 17600.);
  assert (member "speedKt" fix = `Float 382.);
  assert (send (track 3 1) = []);
  let start = List.hd (send (handoff "INITIATION" 4)) in
  assert (sector "controller" start = "16" && sector "pending" start = "08");
  let accepted = List.hd (send (handoff "ACCEPTANCE" 6)) in
  assert (
    sector "controller" accepted = "08" && member "pending" accepted = `Null);
  assert (send (handoff "INITIATION" 4) = []);
  assert (sector "controller" (List.hd (send (track 5 4))) = "08");
  let lh =
    flight "LH" 7 {|<interimAltitude uom="FEET">19000</interimAltitude>|}
  in
  assert (member "interimAltitudeFt" (List.hd (send lh)) = `Float 19000.);
  assert (member "position" (List.hd (send (flight "RH" 8 ""))) = `Null);
  assert (send (track 9 7) = []);
  ignore (send (flight "CL" 11 ""));
  assert (send (track 10 9) = []);
  assert (sector "controller" (List.hd (send (track ~id:"two" 12 11))) = "16")
