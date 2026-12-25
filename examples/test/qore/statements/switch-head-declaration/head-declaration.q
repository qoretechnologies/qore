# for switch-head-declaration.qtest: two declarations in the heads of switch statements, on lines 5 and 13
%modern

int sub first() {
    switch (int x = 1) {
        case 1: return x;
        case 2: return 2;
        default: return 3;
    }
}

int sub second(int a) {
    switch ((int y = a) + 1) {
        default: return y;
    }
}

printf("%d %d\n", first(), second(1));
