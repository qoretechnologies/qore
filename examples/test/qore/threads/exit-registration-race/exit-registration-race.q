%modern
# exit-registration-race.q: a race of exit() with a thread of another runtime that registers with the library
# (qore#8294); the race given by the first argument is set up with dbg_exit_registration_race(), called by name, as it
# is a function of a debug library, and a process-end callback writes its result when exit() ends the process
int race = ARGV[0].toInt();
if (race == 5) {
    # an exit hook that a thread whose registration is refused must not run
    register_exit_hook(sub () { printf("hook ran\n"); });
}
call_function("dbg_exit_registration_race", race, 30000);
printf("exiting\n");
if (race == 8) {
    # exit() is called by the signal thread, which exit() does not count
    Counter never(1);
    set_signal_handler(SIGUSR1, sub (int sig) { exit(0); });
    kill(getpid(), SIGUSR1);
    never.waitForZero();
}
exit(0);
