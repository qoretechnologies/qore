%modern

# two case values that are the same date literal without a zone: the second case can never match, in any time zone,
# so a duplicate is reported, as for any other duplicate case value, also by qcc, which evaluates such a case value
# when the case is matched (qore#8045 follow-up)
date d = date("2024-01-01 12:00:00");
switch (d) {
    case 2024-01-01T12:00:00: print("first\n"); break;
    case 2024-01-01T12:00:00: print("second\n"); break;
}
