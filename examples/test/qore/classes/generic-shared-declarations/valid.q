%modern

namespace Types { class T {} }

class Shared<T> {
    public {
        static int count = 0;
        static int sample = Shared<int>::id(7);
        static *Types::T example = new Types::T();
    }

    const int Increment = 1;
    const Sample = Shared<string>::id("sample");
    static T id(T value) { return value; }
    static T record(T value) {
        Shared::count += Increment;
        return value;
    }
    static U echo<U>(U value) { return value; }
}

printf("%d %s %d %d %d %s\n", Shared<int>::record(4), Shared<string>::record("ok"),
    Shared<string>::echo<int>(9), Shared::count, Shared::sample, Shared::Sample);
