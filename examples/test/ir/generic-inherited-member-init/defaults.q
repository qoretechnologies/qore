%modern
%requires reflection
class G<T> {
    public {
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
