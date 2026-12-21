-- rumur_flags: ['--deadlock-detection', 'off']
-- checker_exit_code: 1
--
-- covers that are suppressed by assumptions should not be recorded
-- https://github.com/Smattr/rumur/issues/369

var
  x: 0 .. 2;

startstate begin
  x := 0;
end;

rule x < 2 ==> begin
  x := x + 1;
  if x = 2 then
    cover "x set to 2" true;
  end;
end;

assume x < 2;
