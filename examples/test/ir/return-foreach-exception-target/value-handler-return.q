%modern
# a return in an on_exit handler of a block in the body of a value foreach in the body of a reference foreach
list<string> log;
list<int> m = (1, 2, 3);
on_exit printf("%s %y\n", log.join(" | "), m);
foreach int x in (\m) {
    x += 10;
    foreach int y in (20, 21) {
        on_exit {
            log += sprintf("body %d %d", x, y);
            if (x == 12 && y == 21) {
                return;
            }
        }
        if (y == 20) {
            continue;
        }
        log += "end " + y;
    }
}
