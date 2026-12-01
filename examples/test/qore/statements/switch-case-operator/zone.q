%modern

# a date of the local time zone made at run time, against case values that are date literals without a zone: the
# literals are dates of the local time zone of the process that runs the code, also when the code was compiled (qcc)
# in another time zone (qore#8045 follow-up)
date d = date("2024-01-01 12:00:00");
switch (d) {
    case 2024-01-01T12:00:00: print("== match\n"); break;
    default: print("== no match\n"); break;
}
switch (d) {
    case < 2024-01-01T12:00:01: print("< match\n"); break;
    default: print("< no match\n"); break;
}
switch (d) {
    case >= 2024-01-01T12:00:00: print(">= match\n"); break;
    default: print(">= no match\n"); break;
}
# a case value that is arithmetic on such literals is evaluated with the zone of the run too, not folded with the zone
# of the compiler (qore#8045 follow-up)
switch (d) {
    case 2023-12-31T12:00:00 + 2D: print("+ == wrong match\n"); break;
    case 2023-12-31T12:00:00 + 1D: print("+ == match\n"); break;
    default: print("+ == no match\n"); break;
}
switch (d) {
    case < 2024-01-02T12:00:00 - 1D + 1s: print("- < match\n"); break;
    default: print("- < no match\n"); break;
}
switch (d) {
    case >= 2024-01-01T13:00:00 - 1h: print("- >= match\n"); break;
    default: print("- >= no match\n"); break;
}
switch (d) {
    case > 2024-01-01T12:00:00 + 0s: print("> wrong match\n"); break;
    default: print("> no match\n"); break;
}
