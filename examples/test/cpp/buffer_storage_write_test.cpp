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

int main() {
    qore_init(QL_MIT);
    test_root();
    test_view();
    qore_cleanup();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("OK\n");
    return 0;
}
