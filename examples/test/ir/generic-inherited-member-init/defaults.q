%modern
%requires reflection
class G<T> {
    public {
        static int shared = 7;
        list<T> xs = ();
        auto nested = new list<list<T>>();
        auto typed = (new list<T>()).fullType();
        T value = "42";
    }
}
class GI inherits G<softint> {}
GI gi();
G<softstring> gs();
foreach auto obj in (gi, gs) {
    printf("obj %s %s %s %y\n", obj.xs.fullType(), obj.nested.fullType(), obj.typed, obj.value);
    auto cls = Class::getClass(obj);
    foreach string n in ("xs", "nested", "typed", "value") {
        auto v = cls.getNormalMember(n).getDefaultValue();
        printf("%s %s %s %y\n", cls.getName(), n, v.fullType(), v);
    }
}
# The caller has a receiver of its own. It must not supply the initializer type arguments.
class Maker<X> {
    auto make() { return new GI(); }
}
printf("maker %s\n", (new Maker<string>()).make().typed);
printf("raw %y\n", Class::forName("G").getNormalMember("typed").getDefaultValue() == "list<T>");
class IntBox inherits G<int> {}
printf("named %s\n", Class::forName("IntBox").getMember("typed").getDefaultValue());
auto handle = Class::getClass(new G<softint>()).getMember("value");
printf("retained %y\n", handle.getClass().getNormalMember("value").getDefaultValue());
foreach auto m in (Class::getClass(gs).getMembers()) {
    if (m.getName() == "typed") {
        printf("iterator %s\n", m.getDefaultValue());
    }
}

# The same generic declaration receives int both directly and through inheritance.
class Bucket<T> {
    public {
        list<T> items = ();
    }
}
class IntBucket inherits Bucket<int> {}
foreach auto bucket in (new Bucket<int>(), new IntBucket()) {
    printf("bucket %s %s\n", bucket.items.fullType(),
        Class::getClass(bucket).getNormalMember("items").getDefaultValue().fullType());
}

# A static member is shared, but its class handle must retain the original lookup type.
sub showMember(string route, object m) {
    auto owner = m.getClass();
    auto value = owner.getNormalMember("value");
    printf("%s %y %s %y %s %s %s %y\n", route, m.isStatic(), m.getType().getName(),
        m.isStatic() ? m.getValue() : m.getDefaultValue(),
        owner.getMember("typed").getDefaultValue(), owner.getMember("xs").getType().getName(),
        value.getType().getName(), value.getDefaultValue());
}
auto concrete = Class::getClass(new G<softint>());
showMember("static", concrete.getStaticMember("shared"));
showMember("lookup", concrete.getMember("shared"));
foreach auto member in (concrete.getMembers()) {
    if (member.getName() == "shared" || member.getName() == "value") {
        showMember(member.getName(), member);
    }
}
showMember("string", Class::getClass(gs).getStaticMember("shared"));
showMember("inherited", Class::forName("GI").getMember("value"));
printf("unbound %s\n", Class::forName("G").getNormalMember("value").getType().getName());
printf("shared default %y\n", concrete.getStaticMember("shared").getDefaultValue()
    == Class::getClass(gs).getStaticMember("shared").getDefaultValue());
