# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file EdifactIterator.qc EDIFACT stream-based iterator class

/*  EdifactIterator.qc Copyright 2026 Qore Technologies, s.r.o.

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


#! The EdifactUtil namespace contains all the definitions in the EdifactUtil module
public namespace EdifactUtil {
    #! Stream-based EDIFACT iterator
    /** This class reads EDIFACT data from an InputStream and iterates over segments.

        @par Example
        @code{.py}
FileInputStream fis("orders.edi");
EdifactIterator i(fis);
while (i.next()) {
    hash<auto> segment = i.getValue();
    printf("Segment: %s = %y\n", segment.tag, segment.data_elements);
}
        @endcode
    */
    public class EdifactIterator inherits EdifactAbstractIterator {
        #! Creates an EdifactIterator from an InputStream
        /** @param is the input stream to read EDIFACT data from
            @param opts optional options hash; see @ref EdifactIteratorOptions for valid options

            @throw EDIFACT-PARSE-ERROR if the data cannot be parsed
        */
        constructor(Qore::InputStream is, *hash<auto> opts) : EdifactAbstractIterator(opts) {
            @assert(is, "input stream cannot be null");
            # Read all data from stream
            string data = readText(is);
            initializeFromData(data);
        }

        #! Creates an EdifactIterator from a string
        /** @param data the EDIFACT data string
            @param opts optional options hash; see @ref EdifactIteratorOptions for valid options

            @throw EDIFACT-PARSE-ERROR if the data cannot be parsed
        */
        constructor(string data, *hash<auto> opts) : EdifactAbstractIterator(opts) {
            initializeFromData(data);
        }
    }

    #! String data EDIFACT iterator
    /** This class reads EDIFACT data from a string and iterates over segments.

        @par Example
        @code{.py}
string edifact_data = "UNB+UNOC:3+SENDER+RECEIVER+260122:1200+REF001'UNH+1+ORDERS:D:96A:UN'...";
EdifactDataIterator i(edifact_data);
while (i.next()) {
    hash<auto> segment = i.getValue();
    printf("Segment: %s\n", segment.tag);
}
        @endcode
    */
    public class EdifactDataIterator inherits EdifactAbstractIterator {
        #! Creates an EdifactDataIterator from a string
        /** @param data the EDIFACT data string
            @param opts optional options hash; see @ref EdifactIteratorOptions for valid options

            @throw EDIFACT-PARSE-ERROR if the data cannot be parsed
        */
        constructor(string data, *hash<auto> opts) : EdifactAbstractIterator(opts) {
            @assert(data.val(), "EDIFACT data cannot be empty");
            initializeFromData(data);
        }
    }

    #! File-based EDIFACT iterator
    /** This class reads EDIFACT data from a file and iterates over segments.

        @par Example
        @code{.py}
EdifactFileIterator i("orders.edi");
while (i.next()) {
    hash<auto> segment = i.getValue();
    printf("Segment: %s = %y\n", segment.tag, segment.data_elements);
}
        @endcode
    */
    public class EdifactFileIterator inherits EdifactAbstractIterator {
        private {
            #! The file path
            string m_path;
        }

        #! Creates an EdifactFileIterator from a file path
        /** @param path the file path to read EDIFACT data from
            @param opts optional options hash; see @ref EdifactIteratorOptions for valid options

            @throw EDIFACT-PARSE-ERROR if the file cannot be read or data cannot be parsed
        */
        constructor(string path, *hash<auto> opts) : EdifactAbstractIterator(opts) {
            @assert(path.val(), "file path cannot be empty");
            m_path = path;

            initializeFromData(readText(EdifactFileIterator::openInput(path)));
        }

        #! Opens the file or location for reading
        /** A <tt>location://</tt> URL is read with FileLocationHandler, a path from the local file

            @param path the path or location

            @return the data as they are stored

            @since %EdifactUtil 1.6
        */
        static Qore::InputStream openInput(string path) {
            # FileLocationHandler checks the creator for a location, and the path is the creator's input (qore#7806)
            if (path =~ /^[a-z]+:\/\//) {
                return FileLocationHandler::getBinaryStreamFromLocation(path);
            }
            check_creator_file_access("the path of an EDIFACT file iterator");
            return new FileInputStream(path);
        }

        #! Returns @ref True if the data of the file or location can be read only once, as those of a named pipe
        /** @param path the path or location, which has been opened

            @return @ref True if the data can be read only once

            @since %EdifactUtil 1.7
        */
        static bool isReadOnce(string path) {
            if (path =~ /^[a-z]+:\/\//) {
                return FileLocationHandler::isReadOnceLocation(path);
            }
            check_creator_file_access("the path of an EDIFACT file iterator");
            *string type = hstat(path).type;
            return exists type && type != "REGULAR" && type != "DIRECTORY";
        }

        #! Returns the file path
        string getPath() {
            return m_path;
        }

        #! Returns the file name (without directory path)
        string getFileName() {
            return basename(m_path);
        }
    }
}
