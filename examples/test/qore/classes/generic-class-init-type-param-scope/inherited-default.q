%modern

# An explicit argument belongs to the child. The default beside it belongs to the parent (#7230).
namespace A {
    public class X { string label() { return "A::X"; } }
    public class Pair<K, V = X> {
        public {
            *K key;
            *V value;
        }
        setValue(auto v) { value = v; }
    }
}
namespace B {
    public class X { string label() { return "B::X"; } }
    public class InNamespace inherits A::Pair<X> {}
    public class Generic<X> inherits A::Pair<X> {}
}

sub check(A::Pair<string> p) {
    p.key = "key";
    p.setValue(new A::X());
    printf("generic: %s %s\n", p.key, p.value.label());
}
B::InNamespace plain();
plain.key = new B::X();
plain.setValue(new A::X());
printf("namespace: %s %s\n", plain.key.label(), plain.value.label());
try {
    plain.setValue(new B::X());
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}
B::Generic<string> generic();
check(generic);
try {
    generic.setValue("child");
} catch (hash<ExceptionInfo> ex) {
    printf("%s\n", ex.err);
}
