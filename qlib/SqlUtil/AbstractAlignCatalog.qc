# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AbstractAlignCatalog.qc the catalog reader of a schema alignment

/*  AbstractAlignCatalog.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! main SqlUtil namespace
public namespace SqlUtil {
    # the catalog reader of the schema alignment that runs in the thread, if its driver has one (qore#9714); a
    # thread_local variable of the module that code outside the module cannot reach; it is not set while the code of the
    # caller (a callback of the alignment) runs
    thread_local *AbstractAlignCatalog sqlutil_align_catalog;

    #! Returns the catalog reader of the schema alignment that runs in the calling thread on a datasource (for the drivers)
    /** @param ds the datasource

        @return the catalog reader, or @ref nothing if no schema alignment with one runs in the thread on \a ds; a driver
        then reads the catalog itself

        @since SqlUtil 3.23.0
    */
    public *AbstractAlignCatalog sub sqlutil_get_align_catalog(Qore::SQL::AbstractDatasource ds) {
        return sqlutil_align_catalog && sqlutil_align_catalog.usesDatasource(ds) ? sqlutil_align_catalog : NOTHING;
    }

    # sets the catalog reader of the thread and returns the one that was set before, which the caller sets again on exit
    *AbstractAlignCatalog sub sqlutil_set_align_catalog(*AbstractAlignCatalog catalog) {
        *AbstractAlignCatalog old = sqlutil_align_catalog;
        sqlutil_align_catalog = catalog;
        return old;
    }

    # sets the catalog reader of the thread again after a callback that can have changed the database ran without it
    nothing sub sqlutil_resume_align_catalog_after_sql(*AbstractAlignCatalog catalog) {
        sqlutil_align_catalog = catalog;
        if (catalog) {
            catalog.catalogChanged();
        }
    }

    #! Reads the catalog for all the objects of a schema description at once while the schema is aligned (for the drivers)
    /** A driver whose @ref AbstractDatabase::getAlignCatalogImpl() "getAlignCatalogImpl()" returns an object of a
        subclass reads the catalog through it in @ref AbstractDatabase::getAlignSql() "AbstractDatabase::getAlignSql()";
        an object is used for one call and by one thread.

        Everything that was read is dropped after every call of an \c sql_callback or \c error_callback, which can change
        the database.  The code of the callbacks, also of an \c info_callback, reads the catalog without the object

        @since SqlUtil 3.23.0
    */
    public class AbstractAlignCatalog {
        private {
            #! the datasource of the alignment
            AbstractDatasource ds;

            #! the number of times that the catalog can have changed since the object was created
            int changes = 0;
        }

        #! Creates the object
        /** @param ds the datasource of the alignment
        */
        constructor(AbstractDatasource ds) {
            self.ds = ds;
        }

        #! Returns @ref True if the object reads the catalog of the given datasource
        final bool usesDatasource(AbstractDatasource ds) {
            return self.ds == ds;
        }

        #! Tells the object that code that can change the database ran
        final catalogChanged() {
            ++changes;
        }
    }
}
