# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore ValueCheckBudget class definition


/** ValueCheckBudget.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Bounds the work of checking one value against the alternatives of union types
/** Each alternative of a union checks the parts of the value again, and an alternative that has a union of its own
    multiplies this at each level, so that the work can grow much faster than the value.  The checks that are made in
    alternatives are therefore counted for the whole value, with a limit that depends on the size of the value.  Checks
    outside of alternatives are not counted: their number is the number of parts of the value.

    A type that tries alternatives, or that checks a number of values that depends on the value, uses the budget of
    the check in progress in the thread, or starts one if there is none.

    @note This class is public only for the other modules of this library with types that try alternatives; it can
    change in any release

    @see @ref dataprovider_check_limit

    @since DataProvider 3.47
*/
public class ValueCheckBudget {
    public {
        #! The checks made in the alternatives of a union are not counted
        const NotCounted = 0;

        #! The checks are not counted, but those in the unions of the alternatives are
        const CountNested = 1;

        #! The checks made in the alternatives of a union are counted
        const Counted = 2;
    }

    private:internal {
        #! The number of checks for each part (list element or hash member) of a value that needs more
        const ChecksPerPart = 100;

        #! The number of parts with this number of checks; it is the most for the part of a value that a union checks
        const MaxParts = 10000;

        #! The number of checks for each further part of the whole value
        /** This is enough for a long list of records with some alternatives, whose checks are not multiplied */
        const ChecksPerFurtherPart = 10;

        #! The number of checks that no value can exceed
        const MaxChecks = 5000000;

        #! The number of parts that count at most, as more would not raise the limit
        /** This also ends the count of a value that has the same list or hash in many places */
        const MaxFurtherParts = (MaxChecks - Priv::BaseChecks - ChecksPerPart * MaxParts) / ChecksPerFurtherPart;

        #! The number of checks after which the check can be cancelled at the latest
        const ChecksPerCancelPoint = 100;

        #! The value that is checked
        auto value;

        #! The number of checks at the next place where the check can be cancelled
        int next_cancel_point = ChecksPerCancelPoint;

        #! The current limit
        int limit = Priv::BaseChecks;

        #! The number of parts that the limit was calculated with
        int parts = 0;

        #! Set when the limit depends on the size of the value
        bool counted = False;

        #! Set when the limit was reached; the check of the value then fails, whatever caught the error
        bool used_up = False;
    }

    #! Creates the budget for the check of a value
    /** @param value the value to check
    */
    private:internal constructor(auto value) {
        self.value = value;
        Priv::alternatives = 0;
        Priv::nested = 0;
        Priv::checks = 0;
        Priv::next_stop = ChecksPerCancelPoint - 1;
        remove Priv::part_limits;
    }

    #! Returns the budget of the check that is in progress in this thread, if any
    /** Only a type that tries alternatives needs the budget, so it is made when it is asked for the first time

        @return the budget of the outermost check, or @ref nothing if no check is in progress
    */
    static *ValueCheckBudget getCurrent() {
        if (!Priv::checked_value) {
            return;
        }
        return Priv::check_budget ?? (Priv::check_budget = new ValueCheckBudget(Priv::checked_value[0]));
    }

    #! Returns @ref True if a check is in progress in this thread
    static bool isInProgress() {
        return exists Priv::checked_value;
    }

    #! Counts one check of a part of the value like useCheck(), if a check is in progress in this thread
    /** @param part the part of the value

        @return @ref True if a check is in progress, @ref False if the caller must start one with run()

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    static bool countCheck(auto part) {
        if (!Priv::checked_value) {
            return False;
        }
        if (Priv::alternatives && (Priv::checks += 1 + (part.typeCode() == NT_LIST || part.typeCode() == NT_HASH
                ? part.size() / Priv::PartsPerCheck : 0)) > Priv::next_stop) {
            Priv::check_budget.stop();
        }
        return True;
    }

    #! Counts the elements or members of a list or hash like useSize(), if a check is in progress in this thread
    /** @param part the list or hash

        @return @ref True if the checks that are made now are counted, @ref False if not, and @ref nothing if no check
        is in progress, so that the caller must start one with run()

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    static *bool countSize(auto part) {
        if (!Priv::checked_value) {
            return;
        }
        if (!Priv::alternatives) {
            return False;
        }
        Priv::check_budget.useSize(part);
        return True;
    }

    #! Runs a check of a value with the budget of the check in progress in this thread, or with a new one
    /** @param value the value to check
        @param check the check to run; it finds the budget with getCurrent()

        @return the value that \a check returns

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached, also if the check has reported it as another error or
        has gone on

        @note A new budget is removed when the check ends, however it ends
    */
    static auto run(auto value, code check) {
        if (Priv::checked_value) {
            return check();
        }
        ValueCheckBudget::begin(value);
        on_exit {
            # inline, as a call can fail at the stack limit, which can also have left the counts of the unions too high
            remove Priv::checked_value;
            remove Priv::check_budget;
            Priv::alternatives = Priv::nested = Priv::checks = 0;
            remove Priv::part_limits;
        }
        auto rv;
        try {
            rv = check();
        } catch (hash<ExceptionInfo> ex) {
            # an error caused by the end of the check is reported as that
            ValueCheckBudget::finishCurrent();
            rethrow;
        }
        ValueCheckBudget::finishCurrent();
        return rv;
    }

    #! Starts the check of a value in this thread; the caller must have made sure that none is in progress
    /** For the types of this module, which do the same as run() without its closure: each call that is in progress is
        copied into every error that is raised in the check.  The caller removes the state of the check in Priv when
        the check ends, however it ends.

        @param value the value to check
    */
    static begin(auto value) {
        Priv::checked_value = (value,);
    }

    #! Raises the error of the limit if the check in progress has reached it; see finish()
    /** @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    static finishCurrent() {
        if (Priv::check_budget) {
            Priv::check_budget.finish();
        }
    }

    #! Counts checks of parts of the value, if they are made in an alternative
    /** @param n the number of parts

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    use(int n = 1) {
        if (Priv::alternatives && (Priv::checks += n) > Priv::next_stop) {
            stop();
        }
    }

    #! Called when more checks were counted than Priv::next_stop: the check can be cancelled here, or it ends
    /** @return @ref True if the check goes on

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    bool stop() {
        if (used_up) {
            throwUsedUp();
        }
        if (Priv::checks >= next_cancel_point) {
            next_cancel_point = Priv::checks + ChecksPerCancelPoint;
            # the start of an iteration raises the error if the thread was cancelled or interrupted, unlike "map"
            while (True) {
                break;
            }
        }
        if (Priv::checks > limit && !counted) {
            # the parts are counted only for the few values that need more than the base number of checks
            counted = True;
            parts = ValueCheckBudget::countParts(value, MaxParts + MaxFurtherParts);
            limit += ChecksPerPart * min(parts, MaxParts) + ChecksPerFurtherPart * max(parts - MaxParts, 0);
        }
        if (Priv::checks > limit) {
            throwUsedUp();
        }
        Priv::next_stop = min(next_cancel_point - 1, limit);
        return True;
    }

    #! Counts one check of a part of the value, or more for a long list or hash, if it is made in an alternative
    /** @param part the part of the value

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    useCheck(auto part) {
        if (Priv::alternatives) {
            use(1 + ValueCheckBudget::getSize(part) / Priv::PartsPerCheck);
        }
    }

    #! Counts the elements or members of a list or hash that is copied or looked at before they are checked
    /** @param part the list or hash

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    useSize(auto part) {
        if (Priv::alternatives) {
            use(ValueCheckBudget::getSize(part) / Priv::PartsPerCheck);
        }
    }

    #! Returns how the checks of the alternatives of a union are counted
    /** Everything is counted in an alternative of another union, whose alternatives multiply the checks.
        Otherwise the checks can only be multiplied for the parts of a list or hash, or by nested unions.

        @param value the value that the union checks
        @param one_check @ref True if the union checks the parts of the value only once

        @return @ref NotCounted, @ref CountNested or @ref Counted
    */
    int getMode(auto value, bool one_check = False) {
        if (Priv::alternatives || Priv::nested) {
            return Counted;
        }
        if (one_check) {
            return NotCounted;
        }
        return value.typeCode() == NT_LIST || value.typeCode() == NT_HASH ? Counted : CountNested;
    }

    #! Starts the check of the alternatives of a union
    /** @param mode how the checks are counted

        @return the number of checks made so far, for useAlternative()
    */
    int enter(int mode) {
        switch (mode) {
            case Counted: ++Priv::alternatives; break;
            case CountNested: ++Priv::nested; break;
        }
        return Priv::checks;
    }

    #! Ends the check of the alternatives of a union
    /** @param mode the argument of enter()
    */
    leave(int mode) {
        switch (mode) {
            case Counted:
                if (Priv::part_limits) {
                    remove Priv::part_limits{Priv::alternatives};
                }
                --Priv::alternatives;
                break;
            case CountNested:
                --Priv::nested;
                break;
        }
    }

    #! Counts the check of one alternative of a union
    /** The limit also applies to each union with the part of the value that it checks, so that the check of a
        small part that needs too many checks is ended early in a large value, too

        @param mode the argument of enter()
        @param start the number returned by enter()
        @param part the part of the value that the union checks

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    useAlternative(int mode, int start, auto part) {
        if (mode != Counted) {
            return;
        }
        # in one call, as this is called for every alternative
        if ((Priv::checks += 1 + Priv::alternatives / Priv::LevelsPerCheck
                + (part.typeCode() == NT_LIST || part.typeCode() == NT_HASH ? part.size() / Priv::PartsPerCheck : 0))
                > Priv::next_stop || Priv::checks - start > Priv::BaseChecks) {
            stopAlternative(start, part);
        }
    }

    #! Called when an alternative was counted and stop() must be called, or the union needs more than the base number
    /** @param start the number returned by enter()
        @param part the part of the value that the union checks

        @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    stopAlternative(int start, auto part) {
        if (Priv::checks > Priv::next_stop) {
            stop();
        }
        int used = Priv::checks - start;
        if (used > Priv::BaseChecks) {
            # the parts are counted once for all alternatives
            int part_limit = Priv::part_limits{Priv::alternatives}
                ?? (Priv::part_limits{Priv::alternatives} = Priv::BaseChecks
                    + ChecksPerPart * ValueCheckBudget::countParts(part, MaxParts));
            if (used > part_limit) {
                limit = part_limit;
                parts = (part_limit - Priv::BaseChecks) / ChecksPerPart;
                throwUsedUp();
            }
        }
    }

    #! Returns @ref True if the limit was reached
    /** An error that was caught while the alternatives of a union are checked must then be raised again instead of
        being taken as a refusal

        @return @ref True if the limit was reached
    */
    bool isUsedUp() {
        return used_up;
    }

    #! Returns @ref True if an error of an alternative means that the check was ended
    /** The error must then be raised again: it says nothing about the value

        @param err the code of the error

        @return @ref True if the limit was reached or the work of the thread was ended (see
        @ref AbstractDataProviderType::isCheckEnded())
    */
    bool isEnded(string err) {
        return used_up || AbstractDataProviderType::isCheckEnded(err);
    }

    #! Raises the error if the limit was reached, also if the error raised then was taken as a refusal
    /** @throw SCHEMA-CHECK-LIMIT-ERROR the limit was reached
    */
    finish() {
        if (used_up) {
            throwUsedUp();
        }
    }

    #! Returns the number of elements or members of a list or hash, and 0 for another value
    private:internal static int getSize(auto part) {
        return part.typeCode() == NT_LIST || part.typeCode() == NT_HASH ? part.size() : 0;
    }

    #! Returns the number of list elements and hash members in a value, at most \a max
    /** @param value the value
        @param max the highest number to return, which also ends the count

        @return the number of parts
    */
    private:internal static int countParts(auto value, int max) {
        int rv = 0;
        list<auto!> todo = ();
        if (value.typeCode() == NT_LIST || value.typeCode() == NT_HASH) {
            push todo, value;
        }
        while (todo) {
            auto v = pop todo;
            rv += v.size();
            if (rv >= max) {
                return max;
            }
            # only the lists and hashes are kept, as the other values have no parts
            foreach auto part in (v.typeCode() == NT_HASH ? v.values() : v) {
                if (part.typeCode() == NT_LIST || part.typeCode() == NT_HASH) {
                    push todo, part;
                }
            }
        }
        return rv;
    }

    #! Raises the error that tells that the check was ended
    private:internal throwUsedUp() {
        used_up = True;
        # every check that is still counted ends here again
        Priv::next_stop = -1;
        throw "SCHEMA-CHECK-LIMIT-ERROR", sprintf("the check of the value was ended before it was known if the value "
            "is valid, as it needs more than %d checks in the alternatives of its type, the limit for %s%d list "
            "elements and hash members%s", limit,
            parts == MaxParts || parts == MaxParts + MaxFurtherParts ? "at least " : "", parts,
            parts >= MaxParts ? "; split a long list into shorter ones" : "");
    }
}

# private namespace for internal definitions
namespace Priv {
# The state of the check in progress is not in the object: the types count here directly, as a call for each part of a
# value would cost more than many checks

#! The number of checks that every value can use
const BaseChecks = 5000;

#! The number of elements or members of a list or hash that count as one more check of it
/** A check looks at all of them, also if it does not check them one by one */
const PartsPerCheck = 20;

#! The number of nested unions after which an alternative counts as one more check
/** An error of a deeper union takes longer to make, as it has the errors of the unions in it */
const LevelsPerCheck = 8;

#! The value whose check is in progress in this thread, if any, as the only element of a list
thread_local *list<auto> checked_value;

#! The budget of the check in progress, if a type has asked for it
thread_local *ValueCheckBudget check_budget;

#! The number of unions whose alternatives are being checked, one in the other; not zero only with a budget
thread_local int alternatives;

#! The number of unions being checked whose nested unions are counted
thread_local int nested;

#! The checks made in alternatives
thread_local int checks;

#! ValueCheckBudget::stop() must be called when more checks than this were made; negative if the limit was reached
thread_local int next_stop;

#! The limits of the unions being checked that needed more than the base number, by their nesting
thread_local *hash<string, int> part_limits;
}
}
