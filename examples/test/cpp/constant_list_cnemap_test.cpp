// standalone check of the name map of a ConstantList (cnemap_t in include/qore/intern/ConstantList.h), which is not
// built by the test suite or by CMake: build it with the compile flags of libqore (CMakeFiles/libqore.dir/flags.make of
// a configured build tree), for example
//   eval g++ $CXX_DEFINES $CXX_INCLUDES $CXX_FLAGS constant_list_cnemap_test.cpp -o cnemap_test -L<build> -lqore
//   LD_LIBRARY_PATH=<build> ./cnemap_test
// The entries are opaque pointers that are never dereferenced.
#include <qore/Qore.h>
#include "qore/intern/ConstantList.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

// opaque entry pointers: the map never reads them
static char entry_storage[1024];
static ConstantEntry* ent(size_t i) {
    return reinterpret_cast<ConstantEntry*>(&entry_storage[i]);
}

// each name is a string of its own, so that equal names have distinct addresses
static std::vector<std::string> names;

static void fill(cnemap_t& m, size_t n) {
    names.clear();
    names.reserve(2 * n + 32);
    for (size_t i = 0; i < n; ++i) {
        names.push_back("K" + std::to_string(i * 7919 % 10007));
        m.append(cnemap_t::value_type(names.back().c_str(), ent(i)));
    }
}

static void test_size(size_t n) {
    printf("size %zu\n", n);
    cnemap_t m;
    fill(m, n);
    CHECK(m.size() == n);

    // a hit through operator[] keeps the entry and the size, whatever the address of the text
    for (size_t i = 0; i < n; ++i) {
        std::string same = names[i];
        CHECK(same.c_str() != names[i].c_str());
        CHECK(m[same.c_str()] == ent(i));
        CHECK(m.size() == n);
    }
    // assignment through operator[] on a hit replaces the entry, in place
    {
        std::string same = names[n / 2];
        m[same.c_str()] = ent(900);
        CHECK(m.size() == n);
        CHECK(m.find(names[n / 2].c_str())->second == ent(900));
        CHECK(m[same.c_str()] == ent(900));
        CHECK((m.begin() + (n / 2))->second == ent(900));
        m[same.c_str()] = ent(n / 2);
    }
    // a miss through operator[] appends a null entry once, at the end
    {
        // the map keeps the pointer of the key, so the text must live as long as the map
        names.push_back("missing");
        const std::string& miss = names.back();
        CHECK(m.find(miss.c_str()) == m.end());
        CHECK(m[miss.c_str()] == nullptr);
        CHECK(m.size() == n + 1);
        CHECK(m[miss.c_str()] == nullptr);
        CHECK(m.size() == n + 1);
        CHECK(m.find("missing") == m.begin() + n);
        m[miss.c_str()] = ent(901);
        CHECK(m.size() == n + 1);
        CHECK(m.find("missing")->second == ent(901));
        CHECK(m["missing"] == ent(901));
    }
    // the others are unchanged and in order
    for (size_t i = 0; i < n; ++i) {
        CHECK(strcmp((m.begin() + i)->first, names[i].c_str()) == 0);
        CHECK(m.find(names[i].c_str()) == m.begin() + i);
    }

    // insert replaces the value on a hit and appends on a miss (as vector_map_t does)
    {
        std::string same = names[0];
        auto r = m.insert(cnemap_t::value_type(same.c_str(), ent(902)));
        CHECK(!r.second);
        CHECK(r.first == m.begin());
        CHECK(r.first->second == ent(902));
        CHECK(m.size() == n + 1);
        auto r2 = m.insert(cnemap_t::value_type("another", ent(903)));
        CHECK(r2.second);
        CHECK(m.size() == n + 2);
        CHECK(m.find("another") == m.begin() + n + 1);
        // the form with an iterator hint ignores the hint
        auto it = m.insert(m.end(), cnemap_t::value_type("another", ent(904)));
        CHECK(it->second == ent(904));
        CHECK(m.size() == n + 2);
    }
    // lower_bound is find
    CHECK(m.lower_bound("another") == m.find("another"));
    CHECK(m.lower_bound("nothing") == m.end());
    const cnemap_t& cm = m;
    CHECK(cm.find("another") == cm.begin() + n + 1);
    CHECK(cm.lower_bound("nothing") == cm.end());

    // erase of a value in the middle and at the end: the others are found at their new positions, also after an append
    {
        std::string gone = names[1];
        m.erase(m.find(gone.c_str()));
        CHECK(m.find(gone.c_str()) == m.end());
        CHECK(m.size() == n + 1);
        CHECK(m.find(names[2].c_str()) == m.begin() + 1);
        m.erase(m.end() - 1);
        CHECK(m.find("another") == m.end());
        names.push_back("fresh");
        m.append(cnemap_t::value_type(names.back().c_str(), ent(905)));
        CHECK(m.find("fresh") == m.end() - 1);
        CHECK(m.find(names[2].c_str()) == m.begin() + 1);
        CHECK(m.find(names[n - 1].c_str()) == m.end() - 3);
        CHECK(m.find("another") == m.end());
    }
    // copy: the copy finds the same values
    {
        cnemap_t c(m);
        CHECK(c.size() == m.size());
        CHECK(c.find("fresh") == c.end() - 1);
        c.clear();
        CHECK(c.size() == 0 && c.find("fresh") == c.end() && c.empty());
        CHECK(m.find("fresh") == m.end() - 1);
    }
    // move construction and move assignment: the target finds the values, and the source is an empty map that works
    {
        cnemap_t c(m);
        cnemap_t d(std::move(c));
        CHECK(d.size() == m.size());
        CHECK(d.find("fresh") == d.end() - 1);
        CHECK(c.find("fresh") == c.end());
        names.push_back("after-move");
        c.append(cnemap_t::value_type(names.back().c_str(), ent(907)));
        CHECK(c.size() == 1 && c.find("after-move") == c.begin());
        cnemap_t e;
        e = std::move(d);
        CHECK(e.size() == m.size() && e.find("fresh") == e.end() - 1);
        CHECK(e["after-move"] == nullptr);
        CHECK(e.size() == m.size() + 1);
    }
    // an erase followed by operator[] and insert (the index is dropped and rebuilt by the next append)
    {
        cnemap_t c(m);
        c.erase(c.begin());
        CHECK(c[names[2].c_str()] != nullptr && c.size() == m.size() - 1);
        names.push_back("after-erase");
        CHECK(c["after-erase"] == nullptr && c.size() == m.size());
        CHECK(c.find("after-erase") == c.end() - 1);
        CHECK(c.insert(cnemap_t::value_type(names.back().c_str(), ent(908))).second == false);
        CHECK(c["after-erase"] == ent(908));
    }
    // clear, then the map is usable again
    m.clear();
    CHECK(m.empty() && m.find(names[0].c_str()) == m.end());
    CHECK(m["again"] == nullptr);
    CHECK(m.size() == 1);
}

// duplicate keys appended (the callers never do it): the first one is found, as a scan finds it
static void test_first_match(size_t n) {
    printf("first match %zu\n", n);
    cnemap_t m;
    fill(m, n);
    names.push_back(names[3]);
    m.append(cnemap_t::value_type(names.back().c_str(), ent(906)));
    CHECK(m.find(names[3].c_str()) == m.begin() + 3);
    CHECK(m[names[3].c_str()] == ent(3));
}

int main() {
    for (size_t n : {15, 16, 17, 40}) {
        test_size(n);
    }
    for (size_t n : {15, 16, 17, 40}) {
        test_first_match(n);
    }
    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("OK\n");
    return 0;
}
