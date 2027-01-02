%modern
# a return in an on_exit handler of a block in the body of a reference foreach, which leaves the loop from the place of a
# continue: the element recorded for the list must raise outside the handler's block, which has been left
list<string> log;
list<int> m = (1, 2, 3);
on_exit printf("%s %y\n", log.join(" | "), m);
foreach int x in (\m) {
    on_exit {
        log += "body " + x;
        if (x == 12) {
            return;
        }
    }
    x += 10;
    if (x == 11) {
        continue;
    }
    log += "end " + x;
}
