// standalone check of the holder accounting and the in-place write pin of QoreBufferNode (hasForeignHolder(),
// beginStorageWrite(), endStorageWrite(), refUnlessStorageWrite(); qore#9576), which is not built by the test suite or
// by CMake: build it with the compile flags of libqore (CMakeFiles/libqore.dir/flags.make of a configured build tree),
// for example
//   eval g++ $CXX_DEFINES $CXX_INCLUDES $CXX_FLAGS buffer_storage_write_test.cpp -o buffer_storage_write_test -L<build> -lqore
//   LD_LIBRARY_PATH=<build> ./buffer_storage_write_test
#include <qore/Qore.h>

#include <cstdio>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

static void test_root() {
    ExceptionSink xsink;
    // the one reference of the "tensor" that created the node
    QoreBufferNode* root = new QoreBufferNode(QoreBufferElementType::Float32, false, 4);
    root->addModuleHolder();
    CHECK(!root->hasForeignHolder());

    // another holder (ex: a buffer returned by Tensor::getBuffer() that was kept)
    root->ref();
    CHECK(root->hasForeignHolder());
    CHECK(root->beginStorageWrite() == -1);
    root->deref(&xsink);
    CHECK(!root->hasForeignHolder());

    // an active write: no reference is handed out, the node is not changed by the refusal
    CHECK(root->beginStorageWrite() == 0);
    CHECK(!root->refUnlessStorageWrite());
    CHECK(root->reference_count() == 1);
    root->endStorageWrite();
    QoreBufferNode* r = root->refUnlessStorageWrite();
    CHECK(r == root);
    CHECK(root->reference_count() == 2);
    CHECK(root->hasForeignHolder());
    r->deref(&xsink);

    // two writes pin independently
    CHECK(root->beginStorageWrite() == 0);
    CHECK(root->beginStorageWrite() == 0);
    root->endStorageWrite();
    CHECK(!root->refUnlessStorageWrite());
    root->endStorageWrite();
    r = root->refUnlessStorageWrite();
    CHECK(r);
    if (r) {
        r->deref(&xsink);
    }

    root->removeModuleHolder();
    root->deref(&xsink);
    CHECK(!xsink);
}

static void test_view() {
    ExceptionSink xsink;
    QoreBufferNode* root = new QoreBufferNode(QoreBufferElementType::Float32, false, 4);
    root->addModuleHolder();
    // a view holds the root; a "tensor" holds the view
    QoreBufferNode* view = root->view(1, 2);
    view->addModuleHolder();
    CHECK(!view->hasForeignHolder());
    CHECK(!root->hasForeignHolder());

    // a foreign holder of the view
    view->ref();
    CHECK(view->hasForeignHolder());
    CHECK(view->beginStorageWrite() == -1);
    view->deref(&xsink);
    CHECK(!view->hasForeignHolder());

    // a foreign holder of the view is seen from the root (the tensor that writes may hold the root: G3)
    view->ref();
    CHECK(root->hasForeignHolder());
    CHECK(root->beginStorageWrite() == -1);
    view->deref(&xsink);
    CHECK(!root->hasForeignHolder());

    // a foreign holder of the root is seen through the view
    root->ref();
    CHECK(view->hasForeignHolder());
    root->deref(&xsink);
    CHECK(!view->hasForeignHolder());

    // a write through the view pins the root, so no reference to the root is handed out either
    CHECK(view->beginStorageWrite() == 0);
    CHECK(!root->refUnlessStorageWrite());
    CHECK(!view->refUnlessStorageWrite());
    view->endStorageWrite();
    QoreBufferNode* r = root->refUnlessStorageWrite();
    CHECK(r);
    if (r) {
        r->deref(&xsink);
    }

    view->removeModuleHolder();
    view->deref(&xsink);
    root->removeModuleHolder();
    root->deref(&xsink);
    CHECK(!xsink);
}


// a declaration that no reference stands for is refused: it must not hide a reference that other code holds (N1)
static void test_over_declaration() {
    ExceptionSink xsink;
    QoreBufferNode* root = new QoreBufferNode(QoreBufferElementType::Float32, false, 4);
    // one reference: the "tensor"'s; a second declaration has no reference to stand for
    root->addModuleHolder();
    root->addModuleHolder();
    root->addModuleHolder();
    CHECK(!root->hasForeignHolder());
    // another holder takes a reference: the refused declarations did not hide it
    root->ref();
    CHECK(root->hasForeignHolder());
    CHECK(root->beginStorageWrite() == -1);
    root->deref(&xsink);
    CHECK(!root->hasForeignHolder());
    root->removeModuleHolder();
    // the declaration that was kept is the only one: the count is back to none
    root->ref();
    CHECK(root->hasForeignHolder());
    root->deref(&xsink);
    root->deref(&xsink);
    CHECK(!xsink);
}

// views that were made before the root had a recorded state, and views of a plain buffer, are accounted for
static void test_view_before_state() {
    ExceptionSink xsink;
    QoreBufferNode* root = new QoreBufferNode(QoreBufferElementType::Float32, false, 4);
    // no state is recorded for the root yet: the view is not listed anywhere
    QoreBufferNode* view = root->view(0, 2);
    root->addModuleHolder();
    // the view holds a reference that no module declared
    CHECK(root->hasForeignHolder());
    CHECK(root->beginStorageWrite() == -1);
    // a module that declares the view afterwards is counted for it: the view is no longer foreign
    view->addModuleHolder();
    CHECK(!root->hasForeignHolder());
    view->ref();
    CHECK(root->hasForeignHolder());
    view->deref(&xsink);
    view->removeModuleHolder();
    view->deref(&xsink);
    CHECK(!root->hasForeignHolder());
    // a view made while the root has a state is listed and goes away cleanly
    for (int i = 0; i < 100; ++i) {
        QoreBufferNode* v = root->view(1, 2);
        CHECK(root->hasForeignHolder());
        v->addModuleHolder();
        CHECK(!root->hasForeignHolder());
        v->removeModuleHolder();
        v->deref(&xsink);
        CHECK(!root->hasForeignHolder());
    }
    root->removeModuleHolder();
    root->deref(&xsink);
    CHECK(!xsink);

    // plain buffers: views come and go and no state is left behind that makes a later holder look foreign
    QoreBufferNode* plain = new QoreBufferNode(QoreBufferElementType::Float32, false, 4);
    for (int i = 0; i < 100; ++i) {
        plain->view(0, 2)->deref(&xsink);
    }
    plain->addModuleHolder();
    CHECK(!plain->hasForeignHolder());
    CHECK(!plain->hasSharedOwner());
    plain->removeModuleHolder();
    plain->deref(&xsink);
    CHECK(!xsink);
}

// a node that is destroyed with declarations that nobody removed leaves nothing for a node at the same address
static void test_destroyed_with_state() {
    ExceptionSink xsink;
    for (int i = 0; i < 100; ++i) {
        QoreBufferNode* root = new QoreBufferNode(QoreBufferElementType::Float32, false, 4);
        root->ref();
        root->addModuleHolder();
        root->addModuleHolder();
        QoreBufferNode* view = root->view(0, 1);
        view->addModuleHolder();
        // released without the matching removals: a module that leaks a declaration must not poison a later buffer
        view->deref(&xsink);
        root->deref(&xsink);
        root->deref(&xsink);
    }
    // a node that the allocator places where one of those was: its one reference is not declared, so it is foreign
    QoreBufferNode* fresh = new QoreBufferNode(QoreBufferElementType::Float32, false, 4);
    CHECK(fresh->hasForeignHolder());
    fresh->addModuleHolder();
    CHECK(!fresh->hasForeignHolder());
    fresh->ref();
    CHECK(fresh->hasForeignHolder());
    fresh->deref(&xsink);
    CHECK(fresh->beginStorageWrite() == 0);
    fresh->endStorageWrite();
    fresh->removeModuleHolder();
    fresh->deref(&xsink);
    CHECK(!xsink);
}

int main() {
    qore_init(QL_MIT);
    test_root();
    test_view();
    test_over_declaration();
    test_view_before_state();
    test_destroyed_with_state();
    qore_cleanup();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("OK\n");
    return 0;
}
