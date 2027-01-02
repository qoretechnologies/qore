# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore Observable class definition

/* Observable.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

    private:internal {
        #! the keys in the map above of the observers whose code stopped the events; see setOwnObserversStopped()
        hash<string, bool> stopped_observers;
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
        addObserver(observer, info);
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
        addObserver(observer, info);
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
        addObserver(observer, info);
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
        addObserver(observer, info);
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
        addObserver(observer, info);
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
        addObserver(observer, info);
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
        addObserver(observer, info);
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
        addObserver(observer, info);
    }

    #! The method deregisters the given observer
    /** @param observer the observer to be deregistered

        @return True if found otherwise False

        If a notification in @ref notifyObservers() is already running when this method is called (from another thread
        or from an observer notified before \a observer), \a observer is skipped if the notification has not yet
        dispatched to it.  A deregistration that occurs between that check and the call to @ref Observer::update()
        (or while @ref Observer::update() is already running) does not prevent that in-flight call from executing.
    */
    bool deregisterObserver(Observer observer) {
        return removeObserver(get_object_unique_hash(observer));
    }

    #! The method deregisters the given observer
    /** @param observer the observer to be deregistered

        @return True if found otherwise False

        If a notification in @ref notifyObservers() is already running when this method is called (from another thread
        or from an observer notified before \a observer), \a observer is skipped if the notification has not yet
        dispatched to it.  A deregistration that occurs between that check and the call to \c update() (or while
        \c update() is already running) does not prevent that in-flight call from executing.

        @note this variant is meant for observer objects implemented in other languages
    */
    bool deregisterObserver(object observer) {
        return removeObserver(get_object_unique_hash(observer));
    }

    #! Registers an observer; one that is registered again needs the events again
    private:internal addObserver(object observer, hash<ObserverEventInfo> info) {
        string key = get_object_unique_hash(observer);
        if (*hash<ObserverEventInfo> prev = observer_map{key}) {
            prev.state.deregistered = True;
        }
        observer_map{key} = info;
        remove stopped_observers{key};
    }

    #! Removes an observer; returns @ref True if it was registered
    private:internal bool removeObserver(string key) {
        *hash<ObserverEventInfo> prev = remove observer_map{key};
        remove stopped_observers{key};
        if (prev) {
            prev.state.deregistered = True;
            return True;
        }
        return False;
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

    #! Returns @ref True if any observer needs the events of this object
    /** An observer that was deleted does not count, nor does an observer whose code stopped the events, nor a
        @ref DataProvider::ForwardingObserver "ForwardingObserver" of an object without such observers.  One whose
        @ref DataProvider::ForwardingObserver::isListening() "isListening()" method raises an exception does not count
        either, unless the exception tells that the thread, its %Program or a limit stopped the call.

        @param except an observer that does not count

        @since DataProvider 3.70
    */
    final bool hasListeners(*Observer except) {
        foreach hash<auto> i in (observer_map.pairIterator()) {
            if (i.value.state.deregistered) {
                continue;
            }
            *object observer = getRegisteredObject(i.value);
            if (!observer || observer == except || stopped_observers{i.key}) {
                continue;
            }
            if (observer instanceof ForwardingObserver) {
                # the error of one observer must not keep the caller from ending the events
                try {
                    if (!cast<ForwardingObserver>(observer).isListening()) {
                        continue;
                    }
                } catch (hash<ExceptionInfo> ex) {
                    # the calling code or the observer's code was stopped: nothing is known of the need for events
                    if (AbstractDataProviderType::isCheckEnded(ex.err)) {
                        return True;
                    }
                    continue;
                }
            }
            return True;
        }
        return False;
    }

    #! Returns the object that was registered, also if it was wrapped; @ref nothing if it was deleted
    private:internal *object getRegisteredObject(hash<ObserverEventInfo> info) {
        # the wrapper belongs to this module
        return info.observer instanceof ObserverWrapper
            ? cast<ObserverWrapper>(info.observer).getObserver()
            : info.observer;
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
        *list<hash<ExceptionInfo>> errors;
        int notified = 0;
        foreach auto info in (observer_map.values()) {
            if (info.state.deregistered) {
                continue;
            }
            try {
                if (!info.event_map || info.event_map{event_id}
                    || (info.filter && info.filter.filter(event_id, data_) && !info.state.deregistered)) {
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

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create both objects (since
        DataProvider 3.70); also if this object was created for sandboxed code that did not create the other one,
        whoever calls the method: use @ref handoverObserversOf() for such objects
    */
    handoverObservers(Observable other) {
        Observable::handoverObserversOf(self, other);
    }

    #! Hands the observers of one Observable object over to another one
    /** As @ref handoverObservers(), but only the calling code decides if it may change the two objects, not the
        sandbox that the source object was created for

        @param source the object whose observers are handed over
        @param target the object that gets them

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create both objects

        @since DataProvider 3.71
    */
    static handoverObserversOf(Observable source, Observable target) {
        if (source == target) {
            return;
        }
        SandboxManager::checkObjectOwnedByCaller(source, "hand over the observers of");
        SandboxManager::checkObjectOwnedByCaller(target, "replace the observers of");
        # the map has no value if no observer was ever registered or after an earlier handover
        if (*hash<string, hash<ObserverEventInfo>> observers = remove source.observer_map) {
            if (*hash<string, hash<ObserverEventInfo>> replaced = target.observer_map) {
                foreach hash<ObserverEventInfo> prev in (replaced.iterator()) {
                    prev.state.deregistered = True;
                }
            }
            target.stopped_observers = remove source.stopped_observers ?? {};
            target.observer_map = observers;
        }
    }

    #! Removes the observers of the calling code if other code still has an observer registered
    /** For subclasses that sandboxed code can be lent, whose call to stop the events then ends only its own
        observation.  An observer belongs to the code that created it, whoever registered it; see
        @ref Qore::SandboxManager::isObjectOwnedByCaller().  An observer that was deleted does not count, nor does one
        whose code stopped the events; see @ref setOwnObserversStopped().  An observer that another thread registers
        during this call may not be seen.

        @param others @ref True if other code depends on the events in another way

        @return @ref True if other code depends on the events; if not, nothing is changed

        @since DataProvider 3.70
    */
    private final bool leaveOtherObservers(bool others = False) {
        list<string> own = ();
        foreach hash<auto> i in (observer_map.pairIterator()) {
            *object observer = getRegisteredObject(i.value);
            if (!observer || SandboxManager::isObjectOwnedByCaller(observer)) {
                own += i.key;
            } else if (!stopped_observers{i.key}) {
                others = True;
            }
        }
        if (others) {
            map removeObserver($1), own;
        }
        return others;
    }

    #! Notes that the calling code stopped the events for its observers, or that it starts them again
    /** The observers stay registered and get events that other code starts, but they do not keep the events going for
        other code; see @ref leaveOtherObservers() and @ref hasListeners().  An observer that is registered again needs
        the events again.

        @param stopped @ref True if the calling code stops the events, @ref False if it starts them
        @param only only for these observers, as an earlier call returned them: to undo that call after an error

        @return the observers for which this call changed something

        @since DataProvider 3.70
    */
    private final list<string> setOwnObserversStopped(bool stopped, *list<string> only) {
        list<string> changed = ();
        foreach string key in (only ?? keys observer_map) {
            *hash<ObserverEventInfo> info = observer_map{key};
            if (!info || (stopped_observers{key} ?? False) == stopped) {
                continue;
            }
            *object observer = getRegisteredObject(info);
            if (!observer || !SandboxManager::isObjectOwnedByCaller(observer)) {
                continue;
            }
            if (stopped) {
                stopped_observers{key} = True;
            } else {
                remove stopped_observers{key};
            }
            changed += key;
        }
        return changed;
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
# Mutable registration state shared between observer_map and any in-flight notifyObservers() iterator
class ObserverEntryState {
    public {
        # Set to True when this registration is deregistered or replaced
        bool deregistered = False;
    }
}

# Stores an observer with any subscribed events
hashdecl ObserverEventInfo {
    # Observer
    Observer observer;

    # event filter object
    *AbstractEventFilter filter;

    # Map of subscribed event IDs; if not set or empty, then all events are registered
    *hash<string, bool> event_map;

    # Shared registration state so an in-flight notifyObservers() skips deregistered entries
    ObserverEntryState state();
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

    # returns the wrapped object, if it was not deleted
    *object getObserver() {
        return obj;
    }

    # calls the wrapped object's update method
    update(string event_id, hash<auto> data_) {
        obj.update(event_id, data_);
    }
}
}