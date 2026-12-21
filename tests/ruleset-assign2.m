-- a variant of ruleset-assign.m where the ruleset contains a startstate
-- https://github.com/Smattr/rumur/issues/372

var x: -128 .. 127;
ruleset i := 0 to 1 do startstate begin x := i; end; end;
rule begin x := 1 - x; end;
