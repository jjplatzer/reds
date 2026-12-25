open Navigation
open Arinc
open Procedure

let row fields =
  let b = Bytes.make 132 ' ' in
  List.iter (fun (i, s) -> Bytes.blit_string s 0 b i (String.length s)) fields;
  Bytes.to_string b

let rejected f =
  match f () with exception Exit -> true | _ -> false

let () =
  let names = Hashtbl.create 4 in
  let add fields = waypoint names (row fields) in
  let a = "N40000000W075000000" and b = "S30000000E150000000" in
  let p = { lon = -75000000; lat = 40000000 } and q = { lon = 150000000; lat = -30000000 } in
  let fix coord = add [4,"EA"; 13,"ABC"; 32,coord] in
  let loc coord = add [4,"P"; 12,"IABC"; 21,"1"; 32,coord] in
  fix a; fix b;
  assert (Hashtbl.find names "ABC" = Fix q);
  loc a; loc b; fix b;
  assert (Hashtbl.find names "ABC" = Localizer p);
  add [4,"D"; 13,"ABC"; 21,"0"; 32,b; 51,"XYZ"; 55,a];
  loc a;
  assert (Hashtbl.find names "ABC" = Navaid q);
  assert (Hashtbl.find names "XYZ" = Navaid p);
  add [4,"DB"; 13,"ABC"; 21,"1"; 55,a];
  assert (Hashtbl.find names "ABC" = Navaid p);
  assert (point (row [32,"N40600000W075000000"]) 32 = None);
  assert (point (row [32,"N40000000W07X000000"]) 32 = None)

let () =
  let c code a b = constraints (row [82,code; 84,a; 89,b]) in
  assert ((c " " "" "").limits = Unrestricted);
  assert ((c "B" "FL100" "05000").limits = Between (5000,10000));
  assert ((c "-" "02500" "").limits = Below 2500);
  assert ((c "+" "02000" "").limits = Above 2000);
  List.iter (fun code ->
    assert (c code "01000" "01500" = { limits = At 1000; reference = Some 1500 }))
    ["G";"I";"X"];
  List.iter (fun code ->
    assert (c code "01000" "01500" = { limits = Above 1000; reference = Some 1500 }))
    ["H";"J";"V"];
  List.iter (fun (code,a,b) -> assert (rejected (fun () -> c code a b)))
    ["B","01000","02000"; "Q","01000",""; "+","1_000",""; " ","","00300"]

let () =
  let a = airport () in
  let center = { lon = 0; lat = 0 } and east = { lon = 10000; lat = 0 }
  and north = { lon = 0; lat = 10000 } in
  let faf = row [29,"START"; 42,"F"; 82,"G"; 84,"01000"; 89,"01500"] in
  let rf turn radius = row [29,"RW09"; 43,turn; 47,"RF"; 56,radius; 106,"CTR"] in
  let route last = decode "TEST" a "H09" [row []; faf; last; row []] in
  let arc = rf "R" "001000" in
  Hashtbl.add a.points "START" north;
  Hashtbl.add a.points "RW09" east;
  Hashtbl.add a.elevations "RW09" 0;
  assert (resolve a "CTR" = Unresolved "CTR");
  assert (route arc = None);
  Hashtbl.add a.points "CTR" center;
  assert (route (rf "L" "001000") = None);
  assert (route (rf "R" "002000") = None);
  assert (route (rf "X" "001000") = None);
  let f = Option.get (route arc) in
  assert (f.runway = "09");
  (match f.path with
   | [first; last] ->
       assert (first.altitude.reference = Some 1000);
       assert (last.altitude.reference = Some 0);
       assert (last.inbound = RF { center; clockwise = true; radius = 1000 })
   | _ -> assert false);
  let straight code = route (row [29,"RW09"; 47,code]) in
  assert (straight "TF" <> None && straight "CF" <> None && straight "DF" = None);
  Hashtbl.replace a.elevations "RW09" 800;
  assert (straight "TF" = None);
  Hashtbl.remove a.elevations "RW09";
  assert (route arc = None)

let () =
  let sites = Hashtbl.create 2 in
  let add site fields = collect sites (row ((6,site) :: fields)) in
  add "TEST" [12,"CSTART"; 21,"0"; 32,"N00010000E000000000"];
  add "TEST" [12,"CSTART"; 21,"2"; 32,"N00000000E000000000"];
  add "TEST" [12,"G" ; 13,"RW09"; 21,"1"; 32,"N00000000E000000000"; 66,"-0010"];
  add "TEST" [12,"FH09"; 38,"0"; 29,"START"; 42,"F"; 84,"01000"];
  add "TEST" [12,"FH09"; 38,"1"; 20,"TRANS"; 29,"OTHER"];
  add "TEST" [12,"FH09"; 38,"1"; 29,"RW09"; 47,"TF"];
  add "NEXT" [12,"FH09"; 38,"0"; 29,"START"; 42,"F"; 84,"01000"];
  add "NEXT" [12,"FH09"; 38,"1"; 29,"RW09"; 47,"TF"];
  match finals sites with
  | [{site = "TEST"; path = [_; last]; _}] -> assert (last.altitude.reference = Some (-10))
  | _ -> assert false

let () =
  let open Terminal in
  let points = Hashtbl.create 8 in
  let a = { lon = -90000000; lat = 30000000 }
  and b = { lon = -91000000; lat = 31000000 } in
  register points "KAAA" "PC" "K4" "TRACE" a;
  register points "KBBB" "PC" "K4" "TRACE" b;
  register points "" "EA" "K4" "TRACE" b;
  assert (resolve points "KAAA" "PC" "K4" "TRACE" = Resolved a);
  assert (resolve points "KAAA" "EA" "K4" "TRACE" = Resolved b);
  assert (resolve points "KCCC" "PC" "K4" "TRACE" = Unresolved "TRACE");
  assert (resolve points "KAAA" "EA" "K5" "TRACE" = Unresolved "TRACE");
  register points "KAAA" "PC" "K4" "TRACE" b;
  assert (resolve points "KAAA" "PC" "K4" "TRACE" = Unresolved "TRACE");
  collect_point points (row [4,"P KAAAK4GRW08R"; 32,"N30000000W090000000"]);
  assert (resolve points "KAAA" "PG" "K4" "RW08R" = Resolved a);
  assert (altitude "-0145" = -145);
  assert (altitude "FL240" = 24000);
  assert (altitude "" <> altitude "00000");
  assert (rejected (fun () -> altitude "12X00"))
