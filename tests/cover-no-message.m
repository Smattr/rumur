-- cover properties without a message should be supported
-- https://github.com/Smattr/rumur/issues/370

var
  x: boolean;

startstate begin
  x := false;
end;

rule begin
  x := !x;
end;

cover !x;
