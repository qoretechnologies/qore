%modern

class Box<V> {}

class Shared<T> {
    public {
        static *T item;
        static list<T> items;
        static hash<string, list<Box<T>>> boxes;
        static auto initialized = new list<T>();
    }

    const T Scalar = 1;
    const Closure = auto sub (T x) { return x; };
}
