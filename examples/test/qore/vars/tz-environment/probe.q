%modern

TimeZone local = TimeZone::get();
TimeZone copy(local.region());
printf("%s %d %d\n", copy.region(), copy.UTCOffset(), copy.hasDST());
foreach string arg in (ARGV) {
    date d = copy.date(int(arg));
    printf("%d %d %s\n", d.getUtcOffset(), d.isDst(), d.currentZoneName());
}
