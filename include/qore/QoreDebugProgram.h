/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  QoreDebugProgram.h

  Program Debug Object Definition

  Qore Programming Language

  Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

  Note that the Qore library is released under a choice of three open-source
  licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
  information.
*/

#ifndef INCLUDE_QORE_QOREDEBUGPROGRAM_H_
#define INCLUDE_QORE_QOREDEBUGPROGRAM_H_

#include <qore/AbstractPrivateData.h>
#include <qore/Restrictions.h>
#include <qore/support.h>

class QoreProgram;
class ExceptionSink;
class AbstractStatement;
class StatementBlock;
class QoreBreakpoint;
class qore_program_private;
class qore_debug_program_private;
class QoreHashNode;
class QoreListNode;

//! defined when QoreDebugProgram::onWarning() exists (Qore 3.0, qore#7789)
#define QORE_HAS_DEBUG_PROGRAM_ON_WARNING 1

//! defined when QoreDebugProgram supports data breakpoints (onDataBreakpoint(), addDataBreakpoint(); Qore 3.0,
//! qore#5565)
#define QORE_HAS_DEBUG_PROGRAM_DATA_BREAKPOINTS 1

enum DebugRunStateEnum : unsigned char {
   DBG_RS_DETACH = 0,
   DBG_RS_RUN = 1,
   DBG_RS_STEP = 2,
   DBG_RS_STEP_OVER = 3,
   DBG_RS_UNTIL_RETURN = 4,
   DBG_RS_STOPPED = 5,    // last run state, see assert in setRunState
   //! a request that a debugger can make for the thread of an event: the thread is detached and is not offered to
   //! the debugger again (no onAttach()) until the debugger takes it back; never a run state of a thread (#3293)
   DBG_RS_DONT_ATTACH = 6,
};

//! supports parsing and executing Qore-language code, reference counted, dynamically-allocated only
/** This class implements a transaction and thread-safe container for qore-language code
    This class implements two-layered reference counting to address problems with circular references.
    When a program has a global variable that contains an object that references the program...
    objects now reference the dependency counter, so when the object's counter reaches zero and
    the global variable list is deleted, then the variables will in turn dereference the program
    so it can be deleted.
*/
class QoreDebugProgram : public AbstractPrivateData {
   friend class qore_program_private;
   friend class qore_debug_program_private;
private:
   //! private implementation
   qore_debug_program_private* priv;

   //! this function is not implemented; it is here as a private function in order to prohibit it from being used
   DLLLOCAL QoreDebugProgram(const QoreDebugProgram&);

   //! this function is not implemented; it is here as a private function in order to prohibit it from being used
   DLLLOCAL QoreDebugProgram& operator=(const QoreDebugProgram&);

protected:
   //! the destructor is private in order to prohibit the object from being allocated on the stack
   /** the destructor will wait till all debug calls are terminated
    */
   DLLLOCAL virtual ~QoreDebugProgram();

public:
   //! creates the object
   DLLEXPORT QoreDebugProgram();

   DLLLOCAL virtual void refForCallback();

   DLLLOCAL virtual void derefForCallback(ExceptionSink* xsink);

   DLLEXPORT void addProgram(QoreProgram *pgm, ExceptionSink* xsink);
   DLLEXPORT void removeProgram(QoreProgram *pgm);
   DLLEXPORT QoreListNode* getAllProgramObjects();

   DLLEXPORT virtual void onAttach(QoreProgram *pgm, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink);

   DLLEXPORT virtual void onDetach(QoreProgram *pgm, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink);

   /**
    * Executed on every step of StatementBlock.
    * @param pgm
    * @param blockStatement
    * @param bkptId breakpoint id if hit otherwise 0
    * @param statement current AbstractStatement of blockStatement being processed. Executed also when blockStatement is entered with value of NULL
    * @param flow loop flow
    * @param rs run state
    * @param rts "run to" statement
    * @param xsink if an error occurs, the Qore-language exception information will be added here
    */
   DLLEXPORT virtual void onStep(QoreProgram *pgm, const StatementBlock *blockStatement, const AbstractStatement *statement, unsigned bkptId, int &flow, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink);

   /**
    * Executed when a function is entered.
    */
   DLLEXPORT virtual void onFunctionEnter(QoreProgram *pgm, const StatementBlock *statement, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink);

   /**
    * Executed when a function is exited.
    */
   DLLEXPORT virtual void onFunctionExit(QoreProgram *pgm, const StatementBlock *statement, QoreValue& returnValue, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink);

   /**
    * Executed when an exception is raised.
    */
   DLLEXPORT virtual void onException(QoreProgram *pgm, const AbstractStatement *statement, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink);

   /**
    * Executed when a thread/program is exited.
    */
   DLLEXPORT virtual void onExit(QoreProgram *pgm, const StatementBlock *statement, QoreValue& returnValue, DebugRunStateEnum &rs, const AbstractStatement* &rts, ExceptionSink* xsink);

   //! Executed when the runtime has a warning for the debugger about a Program that it debugs
   /** The warning that a debugger is attached while AOT code compiled without debugging (\c qcc \c -g) is
       registered into the Program (\c AOT-CODE-WITHOUT-DEBUGGING; \a info: \c label, the binary's label) is given
       once for the Program: when the Program is added to a debugger (in the thread that adds it, after
       the debugger's and the Program's locks are released), or, for code that is registered while the debugger is
       attached, at the next debugger event of the Program (step, function entry or exit, exception, exit or the
       attach of a thread), in the thread of that event; a warning that is pending when the Program is removed from the
       debugger, or is deleted, is not given then, and the next debugger that the Program is added to gets it.

       The default implementation writes \c "warning: " and \a desc to stderr; a debugger that has a protocol of its
       own reimplements it to report the warning to its clients.

       @param pgm the Program
       @param err the warning code
       @param desc the description of the warning
       @param info more information about the warning; may be null
       @param xsink an exception raised here is raised to the code that adds the Program to the debugger when the
       warning is given then, and is discarded when it is given at a debugger event of the Program, where it would be
       raised to the debugged code; may be null

       @since %Qore 3.0
   */
   DLLEXPORT virtual void onWarning(QoreProgram* pgm, const char* err, const char* desc, const QoreHashNode* info,
      ExceptionSink* xsink);

   //! Executed when a thread stops because values watched by data breakpoints changed
   /** Called in the thread that changed the values, at its next debugger event after the change (a step, the exit
       of a function or an exception), with the thread stopped as in onStep(); a write of the value that a watch holds
       does not stop.  See addDataBreakpoint().

       The default implementation does nothing.

       @param pgm the Program
       @param statement the statement of the event: the statement after the change, or the block of the function
       that exits
       @param hits the data breakpoints whose values changed: a list of \c Qore::DataBreakpointHit hashes (\c id,
       \c target, \c old_value, \c new_value); an object in an old value is a weak reference, which gives the object
       while it exists
       @param rs run state
       @param rts "run to" statement
       @param xsink if an error occurs, the Qore-language exception information will be added here

       @since %Qore 3.0
   */
   DLLEXPORT virtual void onDataBreakpoint(QoreProgram* pgm, const AbstractStatement* statement,
      const QoreListNode* hits, DebugRunStateEnum& rs, const AbstractStatement*& rts, ExceptionSink* xsink);

   //! Executed when data breakpoints of local variables end with the scope of their variables
   /** Called in the thread of the variables, which does not stop, when the frame of the variables exits or when a
       comparison finds that a variable is no longer on the stack; such a data breakpoint never stops again and
       cannot be enabled (its \c active key of getDataBreakpoints() is \c False) until it is removed.  A data
       breakpoint that ends when the data of its thread in the Program is deleted is not given.

       The default implementation does nothing.

       @param pgm the Program
       @param ids the IDs of the data breakpoints that ended: a list of integers
       @param xsink the exceptions raised here are ignored, as the thread does not stop

       @since %Qore 3.0
   */
   DLLEXPORT virtual void onDataBreakpointExpired(QoreProgram* pgm, const QoreListNode* ids, ExceptionSink* xsink);

   //! Executed when values watched by data breakpoints were changed by writers that cannot be stopped
   /** A writer with no debugger event of the Program (the code of another Program, a thread that no debugger debugs,
       a C++ thread) cannot be stopped: the next debugger event of any thread of the Program compares the watched
       values that such writers wrote, and the changes are given here, in that thread, which does not stop.

       The default implementation does nothing.

       @param pgm the Program
       @param statement the statement of the event of the thread that found the changes
       @param hits the data breakpoints whose values changed: a list of \c Qore::DataBreakpointHit hashes with
       \c foreign set to \c True and \c writer_tid, the thread that wrote the value, if known
       @param xsink the exceptions raised here are ignored, as the thread does not stop

       @note This virtual method is the last one of the class (appended in %Qore 3.0)

       @since %Qore 3.0
   */
   DLLEXPORT virtual void onDataBreakpointForeignChange(QoreProgram* pgm, const AbstractStatement* statement,
      const QoreListNode* hits, ExceptionSink* xsink);

   //! Adds a data breakpoint, which stops the thread that changes a watched value
   /** @param pgm a Program that this debugger debugs (see addProgram())
       @param target a \c Qore::DataBreakpointTarget hash: \c var, the name of a global variable, or of a local
       variable with \c frame, its frame in the current thread, counted as for \c get_local_vars(); \c path, hash
       keys (strings) and list indices (integers) into the value; \c access, which must be \c "write"
       @param xsink a \c DATA-BREAKPOINT-ERROR exception is raised here if the data breakpoint cannot be added

       @return the ID of the data breakpoint, which is unique among the IDs of breakpoints and data breakpoints, or 0
       if an exception was raised

       @since %Qore 3.0
   */
   DLLEXPORT unsigned addDataBreakpoint(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink);

   //! Checks a data breakpoint without adding it
   /** Makes all the checks of addDataBreakpoint(), and gives what the data breakpoint would watch

       @param pgm a Program that this debugger debugs (see addProgram())
       @param target a \c Qore::DataBreakpointTarget hash, as for addDataBreakpoint()
       @param xsink a \c DATA-BREAKPOINT-ERROR exception is raised here if the data breakpoint cannot be added

       @return a \c Qore::DataBreakpointInfo hash with \c id 0 (with \c kind, \c elements and \c last_value), or
       nullptr if an exception was raised

       @since %Qore 3.0
   */
   DLLEXPORT QoreHashNode* checkDataBreakpoint(QoreProgram* pgm, const QoreHashNode* target, ExceptionSink* xsink);

   //! Removes a data breakpoint
   /** @return 0 for OK, -1 if an exception was raised (\c DATA-BREAKPOINT-ERROR)

       @since %Qore 3.0
   */
   DLLEXPORT int removeDataBreakpoint(QoreProgram* pgm, unsigned id, ExceptionSink* xsink);

   //! Enables or disables a data breakpoint
   /** @return 0 for OK, -1 if an exception was raised (\c DATA-BREAKPOINT-ERROR)

       @since %Qore 3.0
   */
   DLLEXPORT int setDataBreakpointEnabled(QoreProgram* pgm, unsigned id, bool enabled, ExceptionSink* xsink);

   //! Returns the data breakpoints of a Program: a list of \c Qore::DataBreakpointInfo hashes
   /** @return the list, or nullptr if an exception was raised (\c DATA-BREAKPOINT-ERROR)

       @since %Qore 3.0
   */
   DLLEXPORT QoreListNode* getDataBreakpoints(QoreProgram* pgm, ExceptionSink* xsink);

   /**
    * Break specific program thread
    * @return 0 if the operation was successful, -1 if the target program does not allow debugging, -2 if the
    * target program is not attached, or -3 if the thread is not active in the target program or cannot run debugger
    * callbacks
    */
   DLLEXPORT int breakProgramThread(QoreProgram *pgm, int tid) const;

   //! offers a thread that the debugger did not want (DBG_RS_DONT_ATTACH) to the debugger again on its next entry
   /** @return true if the thread has data in the Program (it has entered it); false if not, or if the Program is not
       a debug target of this debugger: then nothing is done

       @since %Qore 3.0
   */
   DLLEXPORT bool attachThread(QoreProgram* pgm, int tid) const;

   //! Notes that the debugger ends a program by cancelling its threads
   /** The threads of the program that end with a \c THREAD-CANCELLED exception end without reporting it as an
       unhandled exception, as their end is not an error; the main thread of the program still raises it to the code
       that runs the program

       @return 0 if the operation was successful, -1 if the target program does not allow debugging, or -2 if the
       target program is not attached

       @since %Qore 3.0
   */
   DLLEXPORT int setProgramTerminating(QoreProgram* pgm) const;

   /**
    * Break program, i.e. all threads
    * @return 0 if the operation was successful, -1 if the target program does not allow debugging, -2 if the
    * target program is not attached, or -3 if no active target program thread can run debugger callbacks
    */
   DLLEXPORT int breakProgram(QoreProgram *pgm) const;

   //! remove programs and wait till the program's last thread terminates
   /**
      @param xsink if an error occurs, the Qore-language exception information will be added here
   */
   DLLEXPORT void waitForTerminationAndClear(ExceptionSink* xsink);

   //! get number of program currently interrupted
   /**
   */
   DLLEXPORT int getInterruptedCount();
};

#endif /* INCLUDE_QORE_QOREDEBUGPROGRAM_H_ */
