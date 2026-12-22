%modern
%requires ../../ExecModeHarness.qm

hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command("printf out; printf err >&2; exit 3");
printf("%d %s %s", r.rc, r.stdout, r.stderr);
