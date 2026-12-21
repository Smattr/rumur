-- this model should not crash Rumur
-- https://github.com/Smattr/rumur/issues/372

var x: -128 .. 127;
startstate begin x := 0; end;
ruleset i := 0 to 1 do rule begin x := i; end; end;
