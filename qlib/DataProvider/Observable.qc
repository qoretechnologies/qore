# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Observable class definition

/** Observable.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the DataProvider module
public namespace DataProvider {
#! This class represents an observable subject that will notify all of its registered observers
/** Any code that has the object can register an observer, also sandboxed code that the object was lent to, and the
    observers are called in the calls that send the events: lend an observable object only if the observers of the
    borrower may run there; otherwise give the borrower an object of its own.
*/
public class Observable {
    private {
        #! maps from object hash -> object
        hash<string, hash<ObserverEventInfo>> observer_map;
    }

    #! The method registers the given observer
    /** @param observer the observer to be registered
        @param ... event IDs for notifications; if no additional arguments are passed, then the observer is
        notified for all events

        @throw EVENT-ERROR type error; additional argument is not a string event ID
    */
    registerObserver(Observer observer, ...) {
        hash<ObserverEventInfo> info = <ObserverEventInfo>{
            "observer": observer,
        };
        if (argv) {
            info = registerObserverEventsArgs(info, argv);
        }
        observer_map{get_object_unique_hash(observer)} = info;
    }

    #! The method registers the given observer
    /** @param observer the observer to be registered
        @param ... event IDs for notifications; if no additional arguments are passed, then the observer is
        notified for all events

        @note this variant is meant for observer objects implemented in other languages
    */
    registerObserver(object observer, ...) {
        hash<ObserverEventInfo> info = <ObserverEventInfo>{
            "observer": observer instanceof Observer ? observer : new ObserverWrapper(observer),
        };
        if (argv) {
            info = registerObserverEventsArgs(info, argv);
        }
        observer_map{get_object_unique_hash(observer)} = info;
    }

    #! The method registers the given observer
    /** @param observer the observer to be registered
        @param event_ids event IDs for notifications; if empty, the observer is notified for all events

        @throw EVENT-ERROR type error; additional argument is not a string event ID
    */
    registerObserverArgs(Observer observer, *list<auto> event_ids) {
        hash<ObserverEventInfo> info = <ObserverEventInfo>{
            "observer": observer,
        };
        if (event_ids) {
            info = registerObserverEventsArgs(info, event_ids);
        }
        observer_map{get_object_unique_hash(observer)} = info;
    }

    #! The method registers the given observer
    /** @param observer the observer to be registered
        @param event_ids event IDs for notifications; if empty, the observer is notified for all events

        @note this variant is meant for observer objects implemented in other languages
    */
    registerObserverArgs(object observer, *list<auto> event_ids) {
        hash<ObserverEventInfo> info = <ObserverEventInfo>{
            "observer": observer instanceof Observer ? observer : new ObserverWrapper(observer),
        };
        if (event_ids) {
            info = registerObserverEventsArgs(info, event_ids);
        }
        observer_map{get_object_unique_hash(observer)} = info;
    }

    #! The method registers the given observer
    /** @param observer the observer to be registered
        @param filter the filter object for events
        @param ... event IDs for notifications; if no additional arguments are passed, then the observer is
        notified for all events

        @throw EVENT-ERROR type error; additional argument is not a string event ID
    */
    registerObserverWithFilter(Observer observer, AbstractEventFilter filter, ...) {
        hash<ObserverEventInfo> info = <ObserverEventInfo>{
            "observer": observer,
            "filter": filter,
        };
        if (argv) {
            info = registerObserverEventsArgs(info, argv);
        }
        observer_map{get_object_unique_hash(observer)} = info;
    }

    #! The method registers the given observer
    /** @param observer the observer to be registered
        @param filter the filter object for events
        @param ... event IDs for notifications; if no additional arguments are passed, then the observer is
        notified for all events

        @note this variant is meant for observer objects implemented in other languages
    */
    registerObserverWithFilter(object observer, AbstractEventFilter filter, ...) {
        hash<ObserverEventInfo> info = <ObserverEventInfo>{
            "observer": new ObserverWrapper(observer),
            "filter": filter,
        };
        if (argv) {
            info = registerObserverEventsArgs(info, argv);
        }
        observer_map{get_object_unique_hash(observer)} = info;
    }

    #! The method registers the given observer
    /** @param observer the observer to be registered
        @param filter the filter object for events
        @param event_ids event IDs for notifications; if empty, the observer is notified for all events

        @throw EVENT-ERROR type error; additional argument is not a string event ID
    */
    registerObserverWithFilterArgs(Observer observer, AbstractEventFilter filter, *list<auto> event_ids) {
        hash<ObserverEventInfo> info = <ObserverEventInfo>{
            "observer": observer,
            "filter": filter,
        };
        if (event_ids) {
            info = registerObserverEventsArgs(info, event_ids);
        }
        observer_map{get_object_unique_hash(observer)} = info;
    }

    #! The method registers the given observer
    /** @param observer the observer to be registered
        @param filter the filter object for events
        @param event_ids event IDs for notifications; if empty, the observer is notified for all events

        @note this variant is meant for observer objects implemented in other languages
    */
    registerObserverWithFilter(object observer, AbstractEventFilter filter, list<auto> event_ids) {
        hash<ObserverEventInfo> info = <ObserverEventInfo>{
            "observer": new ObserverWrapper(observer),
            "filter": filter,
        };
        if (event_ids) {
            info = registerObserverEventsArgs(info, event_ids);
        }
        observer_map{get_object_unique_hash(observer)} = info;
    }

    #! The method deregisters the given observer
    /** @param observer the observer to be deregistered

        @return True if found otherwise False
    */
    bool deregisterObserver(Observer observer) {
        return exists (remove observer_map{get_object_unique_hash(observer)});
    }

    #! The method deregisters the given observer
    /** @param observer the observer to be deregistered

        @return True if found otherwise False

        @note this variant is meant for observer objects implemented in other languages
    */
    bool deregisterObserver(object observer) {
        return exists (remove observer_map{get_object_unique_hash(observer)});
    }

    #! Returns @ref True if any observer is registered
    /** For subclasses, which cannot use the private members of this class when sandboxed code declares them; the
        observers themselves are not returned: a subclass that needs them keeps track of the observers that it
        registers itself

        @since DataProvider 3.12
    */
    final bool hasObservers() {
        return observer_map.size() > 0;
    }

    #! Returns the number of registered observers; see hasObservers()
    /** @since DataProvider 3.12
    */
    final int getObserverCount() {
        return observer_map.size();
    }

    #! The method notifies all subscribed observers
    /** @param event_id unique ID identifying an event
        @param data_ hash representing new data to be passed to observers' update() methods

        Every subscribed observer is notified even if an earlier one failed; an observer that throws
        must not starve the observers registered after it.  Failures are collected and reported as a
        single aggregate exception once every observer has been given the event.

        @throw OBSERVER-NOTIFICATION-ERROR at least one observer (or its event filter) threw while
        handling the event; the exception's \c arg holds the list of the individual
        @ref Qore::ExceptionInfo "ExceptionInfo" hashes in notification order

        @note Observer exceptions reach the caller by design: an event source with a durable cursor
        has no other way to tell a delivered event from a lost one, so it must not be told that a
        failed notification succeeded.  An event source that does not want back-pressure catches
        exceptions from this method itself; see @ref DataProvider::Observer "Observer".

        @since DataProvider 3.6 all observers are notified and failures are reported as an aggregate
        \c OBSERVER-NOTIFICATION-ERROR exception; previously the first failure propagated directly
        and every remaining observer was skipped
    */
    notifyObservers(string event_id, hash<auto> data_) {
        list<hash<ExceptionInfo>> errors();
        int notified = 0;
        foreach hash<ObserverEventInfo> info in (observer_map.iterator()) {
            try {
                if (!info.event_map || info.event_map{event_id}
                    || (info.filter && info.filter.filter(event_id, data_))) {
                    ++notified;
                    info.observer.update(event_id, data_);
                }
            } catch (hash<ExceptionInfo> ex) {
                push errors, ex;
            }
        }
        if (errors) {
            throw "OBSERVER-NOTIFICATION-ERROR", sprintf("%d of %d notified observer%s failed to handle event %y: "
                "%s", errors.size(), notified, notified == 1 ? "" : "s", event_id,
                (foldl $1 + "; " + $2, (map sprintf("%s: %s", $1.err, $1.desc), errors))), errors;
        }
    }

    #! Is this object still generating events
    /** Override this method in base classes to signal when events are no longer being generated
    */
    bool isActive() {
        return True;
    }

    #! Handover observers to another Observable object
    /** The observers of this object replace those of the other object; if this object has no observer, the other object
        keeps its own.

        @param other the Observable object to which observers are handed over
    */
    handoverObservers(Observable other) {
        if (other == self) {
            return;
        }
        # the map has no value if no observer was ever registered or after an earlier handover
        if (*hash<string, hash<ObserverEventInfo>> observers = remove observer_map) {
            other.observer_map = observers;
        }
    }

    #! Registers observer events
    private hash<ObserverEventInfo> registerObserverEventsArgs(hash<ObserverEventInfo> info, list<auto> events) {
        foreach auto event_id in (events) {
            if (event_id.typeCode() != NT_STRING) {
                throw "EVENT-ERROR", sprintf("arguments following the observer must be event ID strings, got "
                    "type %y (%y) in argument %d instead", event_id.type(), event_id, $# + 2);
            }
            info.event_map{event_id} = True;
        }
        return info;
    }
}

#! This class represents an observable subject that waits for external confirmation before raising events
public class DelayedObservable inherits Observable {
    #! Called when all observers have been added to the object
    /** This method is meant to trigger event generation
    */
    abstract observersReady();

    #! Called to stop generating events
    /** By default this method does nothing; override in subclasses to add functionality
    */
    stopEvents() {
    }
}

#! This abstract class can be used to filter events that are raised on an Observer
public class AbstractEventFilter inherits Qore::Serializable {
    #! If this returns @ref True, then the event is raised
    abstract bool filter(string event_id, hash<auto> event);
}
}

# private namespace; not exported
namespace Priv {
# Stores an observer with any subscribed events
hashdecl ObserverEventInfo {
    # Observer
    Observer observer;

    # event filter object
    *AbstractEventFilter filter;

    # Map of subscribed event IDs; if the map is empty, then all events are registered
    hash<string, bool> event_map;
}

# wraps a foreign observer object as an Observer
class ObserverWrapper inherits Observer {
    private {
        object obj;
    }

    # creates the wrapper object
    constructor(object obj) {
        # ensure that the class has a compatible "update()" method
        Class cls = Class::getClass(obj);
        on_error rethrow "OBSERVER-ERROR", sprintf("cannot wrap object of class %y; cannot find a compatible "
            "\"update(string, hash<auto>)\" method: %s: %s", cls.getName(), $1.err, $1.desc);
        # verify that there is an "update()" method that takes string and hash args
        bool ok;
        list<AbstractMethodVariant> variant_list = cls.findNormalMethod("update").method.getVariants();
        foreach AbstractVariant v in (variant_list) {
            if (v.getModifiers() & MC_ABSTRACT) {
                continue;
            }
            list<Type> typelist = v.getParamTypes();
            if (!typelist.size() && (v.getCodeFlags() & CF_USES_EXTRA_ARGS)) {
                ok = True;
                break;
            }
            if (typelist.size() == 1 && (v.getCodeFlags() & CF_USES_EXTRA_ARGS)
                && typelist[0].isAssignableFrom(StringType)) {
                ok = True;
                break;
            }
            if (typelist.size() != 2) {
                continue;
            }
            if (typelist[0].isAssignableFrom(StringType) && typelist[1].isAssignableFrom(HashType)) {
                ok = True;
                break;
            }
        }
        if (!ok) {
            string desc = foldl $1 + "\n" + $2, (
                map sprintf("  - %s", $1.toString()), variant_list
            );
            if (desc) {
                desc = ":\n" + desc;
            }
            throw "VARIANT-MATCH-ERROR", sprintf("no variable compatible with %s::update(string, hash<auto>) {} "
                "could be found; tested %d variant%s%s", cls.getName(), variant_list.size(),
                variant_list.size() == 1 ? "" : "s", desc);
        }
        self.obj = obj;
    }

    # calls the wrapped object's update method
    update(string event_id, hash<auto> data_) {
        obj.update(event_id, data_);
    }
}
}