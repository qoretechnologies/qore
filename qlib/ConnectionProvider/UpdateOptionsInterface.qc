# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore UpdateOptionsInterface class definition

/*  UpdateOptionsInterface.qc Copyright 2016 - 2026 Qore Technologies, s.r.o.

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

#! The ConnectionProvider namespace
/** All public declarations in the %ConnectionProvider module are defined in this namespace
*/
public namespace ConnectionProvider {
#! Interface class inherited by connection classes that declare the @ref AbstractConnection::CF_UPDATE_OPTIONS feature
public class UpdateOptionsInterface inherits Qore::Serializable {
    private {
        #! Closure or call reference to be called when connection options should be automatically updated
        /** The closure or call reference must have the following signature:
            <tt>update_options(hash&lt;auto&gt; options)</tt>
        */
        transient *code update_options;

        #! Logger when postponing update options calls
        transient LoggerInterface postpone_update_options_logger;

        #! Flag to postpone update options calls
        transient bool postpone_update_options;

        #! Storage for postponed options to update
        transient *hash<auto> pending_options;
    }

    #! Can be called to set or clear a closure or call reference to be called when options are automatically updated
    /** The closure or call reference must have the following signature:
        <tt>update_options(hash&lt;auto&gt; options)</tt>

        The callback persists the options that the creator of the object stores.  Code that was lent the object may
        call the callback (see @ref sandbox_lending_policy), but code that may not change the stored options through
        the methods of the object cannot replace or clear it (see checkUpdateOptionsCaller()); the check is made
        before anything changes, also by the overrides of this method, which call it first

        @param update_options the callback to set, or @ref nothing to clear it

        @throw PERMISSION-DENIED the calling code may not replace the callback of the object (see
        @ref ConnectionProvider::AbstractConnection::callerMayUpdateStoredOptions()
        "AbstractConnection::callerMayUpdateStoredOptions()" for a connection)
    */
    setUpdateOptionsCode(*code update_options) {
        checkUpdateOptionsCaller();
        self.update_options = update_options;
    }

    #! Raises an exception if the calling code may not replace the callback that persists the stored options
    /** This implementation allows every caller, so the callback of a class that does not override it can be replaced
        or cleared by any code that holds the object.  The REST connections
        (\c RestClient::AbstractRestConnection, with
        @ref ConnectionProvider::AbstractConnection::callerMayUpdateStoredOptions()
        "AbstractConnection::callerMayUpdateStoredOptions()") and the REST clients override it (as does
        \c RestClientIo::setUpdateOptionsCode() with its own check); any other class whose callback persists the
        options that the creator of a connection stores must override it to refuse code that was lent the object

        @throw PERMISSION-DENIED the calling code may not replace the callback of the object

        @since ConnectionProvider 3.6
    */
    private checkUpdateOptionsCaller() {
    }

    #! Set update options calls to be postponed
    /** Must be coupled with a single call to flushOptionUpdates()
    */
    postponeUpdateOptions(*LoggerInterface logger) {
        if (postpone_update_options) {
            throw "POSTPONE-UPDATE-OPTIONS-ERROR", "Option updates are already postponed";
        }
        postpone_update_options = True;
        if (logger) {
            postpone_update_options_logger = logger;
        }
    }

    #! Set update options calls to no longer be postponed
    flushOptionUpdates() {
        if (!remove postpone_update_options) {
            throw "FLUSH-OPTION-UPDATES-ERROR", "Option updates are not postponed";
        }
        *LoggerInterface logger = remove postpone_update_options_logger;
        if (*hash<auto> h = remove pending_options) {
            doUpdateOptions(logger, h);
        }
    }

    #! Performs the option update in the external system
    private doUpdateOptions(*LoggerInterface logger, hash<auto> new_opts) {
        if (*code update_options = self.update_options) {
            if (postpone_update_options) {
                pending_options += new_opts;
                return;
            }
            try {
                update_options(new_opts);
            } catch (hash<ExceptionInfo> ex) {
                if (logger) {
                    logger.error("Error updating options: %s", log_get_masked_exception_string(ex));
                } else if (SandboxManager::isTerminalIoAllowed()) {
                    stderr.printf("Error updating options: %s", log_get_masked_exception_string(ex));
                }
            }
        }
    }
}
}
