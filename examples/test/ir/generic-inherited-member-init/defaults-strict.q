%new-style
%require-types
%strict-args
%strict-bool-eval
%requires reflection
class Legacy<T> {
    public {
        T value = "42";
        list<T> xs = ();
    }
}
class LegacyInt inherits Legacy<softint> {}
LegacyInt o();
Class c = Class::forName("LegacyInt");
printf("%y %y %s %s\n", o.value, c.getNormalMember("value").getDefaultValue(), o.xs.fullType(),
    c.getNormalMember("xs").getDefaultValue().fullType());
