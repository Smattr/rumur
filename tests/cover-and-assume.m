-- rumur_flags: ['--deadlock-detection', 'off']
-- checker_exit_code: 1
--
-- covers that are suppressed by assumptions should not be recorded
-- https://github.com/Smattr/rumur/issues/369

var
  x: boolean;

startstate begin
  x := false;
end;

rule begin
  cover "only in an aborted transition" true;
  assume false;
end;
