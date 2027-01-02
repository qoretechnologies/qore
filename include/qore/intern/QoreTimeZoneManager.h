/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTimeZoneManager.h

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

#ifndef QORE_TIMEZONEMANAGER_H

#define QORE_TIMEZONEMANAGER_H

#ifdef _QORE_LIB_INTERN
#include "qore/intern/config.h"
#endif

#include <cinttypes>
#include <cstddef>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

class QoreSandboxMemoryAccount;

#ifndef LOCALTIME_LOCATION
#define LOCALTIME_LOCATION "/etc/localtime"
#endif

#ifndef ZONEINFO_LOCATION
#define ZONEINFO_LOCATION "/usr/share/zoneinfo"
#endif

DLLLOCAL extern const char* STATIC_UTC;

//! the time around an instant in which the UTC offset of a zone at the instant is in effect (qore#8178)
/** The UTC offset at the instant is the UTC offset at every time from \c since seconds before the instant up to, but
    not including, \c until seconds after it; either value can be less than the actual time to a change of the UTC
    offset (0 if it is not known), and \c UINT64_MAX means that the UTC offset does not change on that side
*/
struct QoreUTCOffsetSpan {
    //! seconds before the instant in which the UTC offset is the same
    uint64_t since = 0;
    //! seconds after the instant in which the UTC offset is the same
    uint64_t until = 0;
};

// transition info structure
struct QoreTransitionInfo {
   int32_t     utcoff;  // UTC offset in seconds east (negative for west)
   std::string abbr;    // time zone abbreviation (i.e. "EST")
   bool        isdst;   // is daylight standard time?
   bool        isstd;   // transition is standard time (true) or wall clock time (false)
   bool        isutc;   // transition is UTC (true) or local time (false)
};

typedef std::vector<QoreTransitionInfo> trans_vec_t;

struct QoreLeapInfo {
   int64 ttime; // leap second occurrence (UNIX leap time)
   int total;   // total correction after the occurrence
};

struct QoreDSTTransition {
   int64 time;                         // transition time in seconds from the epoch
   const QoreTransitionInfo* trans;    // the local time type from this time until the next transition
};

//! A POSIX TZ string rule, as stored in the footer of a TZif version 2+ file
/** The rule describes local time after the last transition of the file (RFC 9636 / RFC 8536 section 3.3); the
    format is the expanded TZ environment variable format of POSIX.1-2017 "Base Definitions" section 8.3, with the
    version 3 extension of RFC 9636 section 3.3.2 (RFC 8536 section 3.3.1) for the hours of rule times
*/
class QorePosixTzRule {
public:
    //! parses a POSIX TZ string; raises \c TZINFO-ERROR if it is not a valid rule
    /** @param str the TZ string without the footer's newline characters; may contain any byte
        @param len the length of the string in bytes
        @param fn the file name for exception messages
        @param xsink for the exception

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int parse(const char* str, size_t len, const char* fn, ExceptionSink* xsink);

    //! returns the UTC offset in seconds east, the DST flag and the abbreviation for the given time
    /** @param epoch_offset the time in seconds from the epoch
        @param is_dst the DST flag of the local time type is returned here
        @param zone_name the abbreviation of the local time type is returned here
        @param since if not null, the number of seconds from the last transition of the rule at or before the given
        time is returned here, or UINT64_MAX if the rule has no transition then (a rule without daylight saving time,
        or with daylight saving time all year)
        @param span if not null, the time around the given time in which the UTC offset is the same is returned here
        (qore#8178)

        @return the UTC offset in seconds east
    */
    DLLLOCAL int getUTCOffset(int64 epoch_offset, bool& is_dst, const char*& zone_name,
            uint64_t* since = nullptr, QoreUTCOffsetSpan* span = nullptr) const;

    //! returns the UTC offset of standard time in seconds east
    DLLLOCAL int getStandardOffset() const {
        return std_utoff;
    }

    //! returns the abbreviation of standard time
    DLLLOCAL const char* getStandardName() const {
        return std_name.c_str();
    }

    //! returns true if the rule has daylight saving time
    DLLLOCAL bool hasDST() const {
        return has_dst;
    }

private:
    //! the date forms of a rule
    enum class DateForm : unsigned char {
        Julian1,         //!< Jn: day 1 - 365, February 29 is never counted
        Julian0,         //!< n: day 0 - 365, February 29 is counted in leap years
        MonthWeekDay,    //!< Mm.w.d: day d (0 = Sunday) of week w (5 = last) of month m
    };

    //! a rule date and time
    struct DateRule {
        DateForm form = DateForm::MonthWeekDay;
        int day = 0;
        int week = 0;
        int month = 0;
        //! seconds after local midnight; may be negative or more than one day
        int time = 7200;
    };

    //! the type of local time from a transition computed from the rule
    struct YearTransition {
        int64 time;
        bool dst;
    };

    std::string std_name;
    std::string dst_name;
    //! UTC offset of standard time in seconds east
    int std_utoff = 0;
    //! UTC offset of daylight saving time in seconds east
    int dst_utoff = 0;
    bool has_dst = false;
    DateRule start;
    DateRule end;

    //! returns the transitions of the given year in ascending order (0 or 2), and the state of a year without any
    DLLLOCAL unsigned getYearTransitions(int year, YearTransition (&trans)[2], bool& year_dst) const;

    //! returns the UTC time of the given rule date and time in the given year
    DLLLOCAL static int64 getRuleTime(int year, const DateRule& rule, int utoff);
};

class AbstractQoreZoneInfo {
protected:
    // region or time zone locale name (i.e. "Europe/Prague" or "-06:00" for UTC - 06:00)
    std::string name;
    // UTC offset in seconds east; defaults to UTC until a standard type is found
    int utcoff;
    // true if the zone ever has daylight savings time, false if not
    bool has_dst;

    // returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
    /** if \a span is not null, the time around the given time in which the UTC offset is the same is returned there
        (qore#8178)
    */
    DLLLOCAL virtual int getUTCOffsetImpl(int64 epoch_offset, bool& is_dst, const char*& zone_name,
            QoreUTCOffsetSpan* span) const = 0;

    //! for creating offset zones
    DLLLOCAL AbstractQoreZoneInfo(int n_utcoff, const std::string& n_name) : name(n_name), utcoff(n_utcoff), has_dst(false) {
    }

public:
    DLLLOCAL AbstractQoreZoneInfo() : utcoff(0), has_dst(false) {
    }

    //! creates the zone with the given name
    /** A zoneinfo file in the directory of the local time file is named by its region (issue #3736): the directory is
        removed from the name if a canonical region name follows it; the name is used for display and serialization
        only, never to find a file
    */
    DLLLOCAL AbstractQoreZoneInfo(const std::string& n_name, int n_utcoff = 0);

    virtual DLLLOCAL ~AbstractQoreZoneInfo() {
    }

    // returns general UTC offset for the time zone's standard time in seconds east
    DLLLOCAL int getUTCOffset() const {
        return utcoff;
    }

    // returns the UTC offset for the given time given as seconds from the epoch (1970-01-01Z)
    DLLLOCAL int getUTCOffset(int64 epoch_offset) const {
        const char* temp;
        bool is_dst;
        return getUTCOffsetImpl(epoch_offset, is_dst, temp, nullptr);
    }

    // returns the UTC offset for the given time given as seconds from the epoch (1970-01-01Z) and the time around it
    // in which the UTC offset is the same (qore#8178)
    DLLLOCAL int getUTCOffset(int64 epoch_offset, QoreUTCOffsetSpan& span) const {
        const char* temp;
        bool is_dst;
        return getUTCOffsetImpl(epoch_offset, is_dst, temp, &span);
    }

    // returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
    DLLLOCAL int getUTCOffset(int64 epoch_offset, bool& is_dst) const {
        const char* temp;
        return getUTCOffsetImpl(epoch_offset, is_dst, temp, nullptr);
    }

    // returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
    DLLLOCAL int getUTCOffset(int64 epoch_offset, bool& is_dst, const char*& zone_name) const {
        return getUTCOffsetImpl(epoch_offset, is_dst, zone_name, nullptr);
    }

    // returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
    // and, if \a span is not null, the time around it in which the UTC offset is the same (qore#8178)
    DLLLOCAL int getUTCOffset(int64 epoch_offset, bool& is_dst, const char*& zone_name, QoreUTCOffsetSpan* span)
            const {
        return getUTCOffsetImpl(epoch_offset, is_dst, zone_name, span);
    }

    // returns true if the zone has daylight savings time ever
    DLLLOCAL bool hasDST() const {
        return has_dst;
    }

    DLLLOCAL const char* getRegionName() const {
        return name.c_str();
    }

    // static versions of methods follow which perform null-pointer check on the passed zone

    // returns general UTC offset for the time zone's standard time in seconds east
    DLLLOCAL static int getUTCOffset(const AbstractQoreZoneInfo* zone) {
        return zone ? zone->getUTCOffset() : 0;
    }

    // returns the UTC offset for the given time given as seconds from the epoch (1970-01-01Z)
    DLLLOCAL static int getUTCOffset(const AbstractQoreZoneInfo* zone, int64 epoch_offset) {
        return zone ? zone->getUTCOffset(epoch_offset) : 0;
    }

    // returns the UTC offset for the given time given as seconds from the epoch (1970-01-01Z) and the time around it
    // in which the UTC offset is the same (qore#8178)
    DLLLOCAL static int getUTCOffset(const AbstractQoreZoneInfo* zone, int64 epoch_offset, QoreUTCOffsetSpan& span) {
        if (zone) {
            return zone->getUTCOffset(epoch_offset, span);
        }
        span.since = UINT64_MAX;
        span.until = UINT64_MAX;
        return 0;
    }

    // returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
    DLLLOCAL static int getUTCOffset(const AbstractQoreZoneInfo* zone, int64 epoch_offset, bool& is_dst) {
        if (zone)
            return zone->getUTCOffset(epoch_offset, is_dst);
        is_dst = false;
        return 0;
    }

    // returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
    DLLLOCAL static int getUTCOffset(const AbstractQoreZoneInfo* zone, int64 epoch_offset, bool& is_dst, const char*& zone_name) {
        if (zone)
            return zone->getUTCOffset(epoch_offset, is_dst, zone_name);
        is_dst = false;
        zone_name = "UTC";
        return 0;
    }

    // returns true if the zone has daylight savings time ever
    DLLLOCAL static bool hasDST(const AbstractQoreZoneInfo* zone) {
        return zone ? zone->has_dst : false;
    }

    DLLLOCAL static const char* getRegionName(const AbstractQoreZoneInfo* zone) {
        return zone ? zone->getRegionName() : STATIC_UTC;
    }

    static std::string& localtime_path_prefix;
    static std::string& localtime_location;
};

// offsets are normally in the range of -12 to +14 UTC
// implements a simple offset from UTC
class QoreOffsetZoneInfo : public AbstractQoreZoneInfo {
protected:
   DLLLOCAL virtual int getUTCOffsetImpl(int64 epoch_offset, bool& is_dst, const char*& zone_name,
         QoreUTCOffsetSpan* span) const {
      zone_name = name.c_str();
      is_dst = false;
      if (span) {
         span->since = UINT64_MAX;
         span->until = UINT64_MAX;
      }
      return utcoff;
   }
public:
   DLLLOCAL QoreOffsetZoneInfo(std::string& n_name, int seconds_east) : AbstractQoreZoneInfo(seconds_east, n_name) {
   }
   DLLLOCAL QoreOffsetZoneInfo(const char* n_name, int seconds_east) : AbstractQoreZoneInfo(seconds_east, n_name) {
   }
};

//! a time zone read from a TZif file (RFC 9636, which obsoletes RFC 8536)
/** Version 2 and higher files are read from their 64-bit data block and footer; version 1 files from their 32-bit
    data block.  The object is immutable after construction.
*/
class QoreZoneInfo : public AbstractQoreZoneInfo {
protected:
   bool valid;

   // transitions in strictly ascending order of time
   typedef std::vector<QoreDSTTransition> dst_transition_vec_t;
   dst_transition_vec_t QoreDSTTransitions;

   // QoreTransitionInfo array; the transitions point into it, so it is not modified after the transitions are set
   trans_vec_t tti;

   // leap info vector
   typedef std::vector<QoreLeapInfo> leap_vec_t;
   leap_vec_t leapinfo;

   // the footer rule for times on or after the last transition, if the file has a nonempty footer TZ string
   std::unique_ptr<QorePosixTzRule> footer;

   // returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
   DLLLOCAL virtual int getUTCOffsetImpl(int64 epoch_offset, bool& is_dst, const char*& zone_name,
         QoreUTCOffsetSpan* span) const;

   // parses the TZif data in the given buffer; returns 0 for OK, -1 if an exception was raised
   DLLLOCAL int parse(const unsigned char* data, size_t len, const char* fn, ExceptionSink* xsink);

   // parses one data block of the given time size (4 or 8) at the given offset after its header
   DLLLOCAL int parseDataBlock(const unsigned char* data, size_t offset, unsigned time_size, const uint32_t* counts,
         const char* fn, ExceptionSink* xsink);

   // sets the standard UTC offset of the zone and the DST flag after the data has been read
   DLLLOCAL int setStandardInfo(ExceptionSink* xsink);

   // checks the size of and parses the TZif data read from a file and sets the object valid if it can be used
   DLLLOCAL void init(const unsigned char* data, size_t len, const char* fn, ExceptionSink* xsink);

public:
   //! the maximum size of a TZif file that is read; real zoneinfo files are less than 8 KiB
   DLLLOCAL static constexpr size_t MaxFileSize = 1024 * 1024;

   //! the maximum number of transitions in a TZif data block; real zoneinfo files have a few hundred
   DLLLOCAL static constexpr uint32_t MaxTransitions = 10000;

   //! returns the approximate size of the zone in memory in bytes
   DLLLOCAL size_t memorySize() const;

   //! creates the zone from the zoneinfo file at exactly the given path, subject to the file-system policy
   /** @param n_name the name of the zone
       @param path the path of the file, opened as given
       @param xsink an exception is raised here if the file cannot be read or used; the object is then not valid
   */
   DLLLOCAL QoreZoneInfo(std::string& n_name, const char* path, ExceptionSink* xsink);

   //! creates the zone from the TZif data of a file that was read already
   /** @param n_name the name of the zone
       @param data the data of the file
       @param len the length of \a data in bytes
       @param fn the name of the file for error messages
       @param xsink an exception is raised here if the data cannot be used; the object is then not valid
   */
   DLLLOCAL QoreZoneInfo(std::string& n_name, const unsigned char* data, size_t len, const char* fn,
         ExceptionSink* xsink);

   DLLLOCAL QoreZoneInfo(const QoreZoneInfo&) = delete;
   DLLLOCAL QoreZoneInfo& operator=(const QoreZoneInfo&) = delete;

   DLLLOCAL virtual ~QoreZoneInfo() {
   }

   DLLLOCAL operator bool() const {
      return valid;
   }

   DLLLOCAL const trans_vec_t &getTransitionList() const {
      return tti;
   }
};

//! a time zone with a name of its own and the data of another zone
/** Each name that reaches a zoneinfo file has a zone of its own, which shares the data of the zone of the file
*/
class QoreAliasZoneInfo : public AbstractQoreZoneInfo {
public:
   DLLLOCAL QoreAliasZoneInfo(const std::string& n_name, const AbstractQoreZoneInfo* n_target);

protected:
   //! the zone with the data
   const AbstractQoreZoneInfo* target;

   DLLLOCAL virtual int getUTCOffsetImpl(int64 epoch_offset, bool& is_dst, const char*& zone_name,
         QoreUTCOffsetSpan* span) const;
};

struct stat;

#ifdef _Q_WINDOWS
class QoreWindowsZoneInfo : public AbstractQoreZoneInfo {
protected:
   QoreString display,  // display name for the zone from the registry
      daylight,         // name for daylight savings time for the zone from the registry
      standard;         // standard name for the zone from the registry

   bool valid,          // is the object valid
      rule,             // is it based on a rule
      daylight_first;   // is the first transition in the year a transition to daylight savings time?

   // UTC offset for daylight savings time in seconds east
   int dst_off;

   // DST transition times
   SYSTEMTIME daylight_date, standard_date;

   // returns the UTC offset and local time zone name for the given time given as seconds from the epoch (1970-01-01Z)
   DLLLOCAL virtual int getUTCOffsetImpl(int64 epoch_offset, bool& is_dst, const char*& zone_name,
         QoreUTCOffsetSpan* span) const;

   // given a year, get the epoch offsets in seconds for DST and standard time
   DLLLOCAL void getTransitions(int year, int64 &dst, int64 &std) const;

public:
   DLLLOCAL QoreWindowsZoneInfo(const char* name, ExceptionSink *xsink);

   DLLLOCAL virtual ~QoreWindowsZoneInfo() {
   }

   DLLLOCAL operator bool() const {
      return valid;
   }
};
#endif

//! The largest UTC offset, in seconds each way, that code can give as a number: less than a day
constexpr int QORE_MAX_UTC_OFFSET = 24 * 3600 - 1;

//! The largest UTC offset, in seconds each way, that serialized data can have: that of a date written as "+99:99:99"
/** Dates in text have two digits for each part of their offset, and such a date and its zone can be serialized
*/
constexpr int QORE_MAX_DATA_UTC_OFFSET = 99 * 3600 + 99 * 60 + 99;

class QoreTimeZoneManager {
public:
    //! returns the lock of the zone map, for the fork handlers (internal)
    DLLLOCAL QoreRWLock& getZoneLockForFork() const {
        return rwl;
    }

    //! returns the lock of the UTC offset zones, for the fork handlers (internal)
    DLLLOCAL QoreRWLock& getOffsetLockForFork() const {
        return rwl_offset;
    }

protected:
    // read-write lock to manage real (non-offset) zone info objects
    mutable QoreRWLock rwl;

    // read-write lock to guard access to offset custom zone info objects
    mutable QoreRWLock rwl_offset;

    // time zone info map (ex: "Europe/Prague" -> QoreZoneInfo*)
    typedef std::map<std::string, AbstractQoreZoneInfo* > tzmap_t;

    // offset map type
    typedef std::map<int, QoreOffsetZoneInfo* > tzomap_t;

    unsigned tzsize;

    // our utc offset in seconds east of UTC
    int our_utcoffset;

    //! the zoneinfo directory; changed only by a test hook in debug builds, under rwl (dbgSetZoneinfoRoot())
    QoreString root;
    tzmap_t tzmap;

#ifndef _Q_WINDOWS
public:
    //! the SHA-256 digest of the data of a zoneinfo file
    typedef std::array<unsigned char, 32> ZoneDigest;

private:
    //! the identity of the data of a zone: the file it was read from and the data
    struct ZoneIdentity {
        dev_t dev;
        ino_t ino;
        ZoneDigest digest;

        DLLLOCAL bool operator<(const ZoneIdentity& other) const {
            if (dev != other.dev) {
                return dev < other.dev;
            }
            if (ino != other.ino) {
                return ino < other.ino;
            }
            return digest < other.digest;
        }
        DLLLOCAL bool operator==(const ZoneIdentity& other) const {
            return dev == other.dev && ino == other.ino && digest == other.digest;
        }
    };
    typedef std::map<ZoneIdentity, QoreZoneInfo*> identity_map_t;
    //! the zones with the data of each file and data; never returned themselves
    identity_map_t identity_map;

    //! the zone of a name and the identity of its data
    struct AliasZone {
        AbstractQoreZoneInfo* zone;
        ZoneIdentity id;
    };
    typedef std::map<std::string, AliasZone> alias_map_t;
    //! the zones of region names
    alias_map_t region_aliases;
    //! the zones of zoneinfo paths, by the path as given
    alias_map_t path_aliases;
    typedef std::map<std::string, std::string> spelling_map_t;
    //! the canonical names of the spellings of regions that restricted code used (at most MaxRestrictedSpellings)
    spelling_map_t restricted_spellings;
    //! the spellings of regions that code that is not restricted used after max_spelling_zones spellings got zones of
    //! their own, with the name of the entry in the zoneinfo directory that each reaches (at most
    //! max_spelling_names; qore#7592)
    spelling_map_t spelling_names;
    //! the number of zones of spellings: region names that are not the name of the entry in the zoneinfo directory
    //! that they reach (case variants, names through links to directories), which code that is not restricted
    //! created (qore#7592)
    size_t spelling_zones = 0;
    //! the most zones of spellings (MaxSpellingZones; changed only by a test hook in debug builds)
    size_t max_spelling_zones = MaxSpellingZones;
    //! the most entries in spelling_names (MaxSpellingNames; changed only by a test hook in debug builds)
    size_t max_spelling_names = MaxSpellingNames;
#ifdef DEBUG
    //! the number of zoneinfo files of regions opened (a test hook)
    std::atomic<uint64_t> dbg_region_file_reads{0};
#endif
    //! zones whose name reaches another file or other data now; kept as dates refer to them
    std::vector<AbstractQoreZoneInfo*> retired_zones;

public:
    //! What a time zone that code governed by a sandbox loads from a path is charged to (qore#7566)
    /** The accounts of every member of the sandbox that governs the calling code (the composite of all its
        sandboxes; never the account of a composite, which is new for each resolution) and the isolation domain of
        that code.  Zones are never freed, so the charges are permanent.
    */
    class SandboxTzCharge {
    public:
        DLLLOCAL SandboxTzCharge() = default;
        DLLLOCAL SandboxTzCharge(const SandboxTzCharge&) = delete;
        DLLLOCAL SandboxTzCharge& operator=(const SandboxTzCharge&) = delete;
        DLLLOCAL ~SandboxTzCharge();

        //! the referenced accounts of the members of the governing sandbox
        std::vector<QoreSandboxMemoryAccount*> accounts;
        //! the isolation domain of the calling code; empty if none
        std::string domain;
        //! the referenced managers whose file-system policies decide, for a Program that is parsed (the
        //! %set-time-zone directive); empty for the code that runs, whose policy the thread gives
        std::vector<QoreSandboxManager*> policy_managers;
    };

    //! loads the zone that the %set-time-zone directive names with a path in a Program that sandboxes govern
    //! (qore#7566)
    /** @param name the path
        @param managers the managers that govern the Program and the code that parses it (borrowed; composites are
        flattened)
        @param xsink for the exception if the path cannot be used or loaded

        @return the zone, or nullptr if an exception was raised
    */
    DLLLOCAL const AbstractQoreZoneInfo* findLoadSandboxDirectivePath(const char* name,
            const std::vector<QoreSandboxManager*>& managers, ExceptionSink* xsink);

    //! the most time zone names that code of one isolation domain can load from paths (qore#7566)
    static constexpr int64_t MaxDomainPathZones = 256;
    //! the most memory in bytes that the time zones that code of one isolation domain loads from paths can use
    static constexpr int64_t MaxDomainPathBytes = 32 * 1024 * 1024;

private:
    //! the time zone names and memory charged to each isolation domain (qore#7566); changed under rwl
    std::map<std::string, std::pair<int64_t, int64_t>> domain_tz_use;

    //! the result of charging a new zone name to a sandbox (qore#7566)
    enum TzChargeResult { TZC_OK, TZC_SANDBOX_ZONES, TZC_SANDBOX_BYTES, TZC_DOMAIN };

    //! checks that every account and the domain have room for a new zone name of \a bytes; called under rwl
    /** Creates the domain's entry, so that the commit cannot fail; changes no counter
    */
    DLLLOCAL TzChargeResult checkSandboxZone(const SandboxTzCharge& charge, int64_t bytes);
    //! charges a new zone name of \a bytes to every account and the domain; called under rwl after
    //! checkSandboxZone(); cannot fail
    DLLLOCAL void commitSandboxZone(const SandboxTzCharge& charge, int64_t bytes) noexcept;

    //! raises the error of a charge that failed
    DLLLOCAL static void raiseChargeError(TzChargeResult res, const char* name, ExceptionSink* xsink);

    //! returns the zone of a name for the data of a zoneinfo file, creating it if needed
    /** @param over_limit not nullptr if \a name is a spelling of a region (qore#7592): a new entry is created only
        while fewer than max_spelling_zones spellings have zones; otherwise \c *over_limit is set to true and
        \c nullptr is returned without an exception
    */
    DLLLOCAL const AbstractQoreZoneInfo* getZone(const std::string& name, const std::string& data,
            const struct stat& sbuf, const std::string& primary_name, bool region, alias_map_t& aliases,
            const char* label, ExceptionSink* xsink, const SandboxTzCharge* charge = nullptr,
            bool* over_limit = nullptr);

    //! prepares the charge of a path zone that the calling code, which a sandbox governs, loads (qore#7566)
    /** Fails closed: raises an exception if the name is not an absolute path without \c ".", \c ".." or empty
        components, if no sandbox governs the code (code restricted only by its parse options cannot load paths), if
        any of its sandboxes has no time zone path budget, or if its isolation domain is mixed

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL static int prepareSandboxCharge(const char* name, SandboxTzCharge& charge, ExceptionSink* xsink,
            const std::vector<QoreSandboxManager*>* managers = nullptr);

    //! raises the error of a path that code that a sandbox governs cannot load (qore#7566)
    /** @param directive true for the %set-time-zone directive
    */
    DLLLOCAL static void raiseSandboxPathError(const char* name, bool directive, const char* reason,
            ExceptionSink* xsink);

    //! checks the name against the file-system policy of each of the charge's policy managers (qore#7566)
    /** An error that is no refusal, such as a cancellation during the check, is raised with its own code and with the
        text for a path that the policy does not permit.

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL static int checkPolicyManagers(const char* name, const SandboxTzCharge& charge, ExceptionSink* xsink);

public:
    //! returns true if the calling code, which is restricted, may load a path at all: every sandbox that governs it
    //! grants a budget (qore#7566); code restricted only by its parse options cannot
    DLLLOCAL static bool callerSandboxGrantsPaths();

    //! returns true if the calling code is restricted for time zone paths (qore#7566): restricted code (see
    //! callerRestricted()), code that any sandbox governs (also in a system-policy call) and library code that
    //! untrusted code loaded while it is initialized
    DLLLOCAL static bool callerRestrictedForPaths();
private:

    //! raises the error for a path that the policy does not permit
    DLLLOCAL static void raisePathDenied(const char* name, const char* code, ExceptionSink* xsink);
#else
    //! the number of zones loaded from paths in the process
    unsigned path_zone_count = 0;
    //! the number of zones of spellings of time zone keys: names that differ from a key's stored name in case
    //! (qore#7783; at most MaxSpellingZones)
    size_t win_spelling_zones = 0;
#endif

    // standard (unlocked) zone offset map
    tzomap_t tzo_std_map;

    // custom (locked) zone offset map
    tzomap_t tzomap;

    // pointer to our regional time information
    AbstractQoreZoneInfo* localtz;
    std::string localtzname;

#ifdef _Q_WINDOWS
    DLLLOCAL const AbstractQoreZoneInfo* processFile(const char* fn, bool use_path, ExceptionSink *xsink);
#endif

    // to set the local time zone information from a file
    DLLLOCAL int setLocalTZ(QoreString fname, bool quiet = false);

    DLLLOCAL int setLocalTZ(std::string fname, AbstractQoreZoneInfo* tzi);

    DLLLOCAL void setFromLocalTimeFile();

    DLLLOCAL void init_intern(QoreString& TZ);

#ifndef _Q_WINDOWS
    //! finds or loads a region; the lock must not be held
    /** Reads the zoneinfo file of a canonical region name in the zoneinfo directory without the lock and caches the
        zone under the write lock; see findLoadRegion().  If the file does not exist, \c "UTC", \c "Etc/UTC" and
        \c "GMT" are made from data built into the library (qore#10334)

        @param region the region name
        @param xsink an exception is raised here if the region cannot be loaded
        @param restricted true if restricted code loads the region: it gets the zone of the canonical name of the
        file reached (its path in the zoneinfo directory with the links resolved, on macOS its true name), so that the
        names that restricted code adds are bounded by the files of the zoneinfo directory; other code gets the zone
        named as given, except for a spelling beyond the limit of spellings (see loadSpelling())
    */
    DLLLOCAL const AbstractQoreZoneInfo* loadRegion(const char* region, ExceptionSink* xsink, bool restricted);

    //! returns the zone of a region spelling that code that is not restricted loads (qore#7592)
    /** A spelling is a region name that is not the name of the entry in the zoneinfo directory that it reaches (a case
        variant on a file system that does not distinguish case, a name through a link to a directory).  It gets a
        zone of its own, named as given, while fewer than max_spelling_zones spellings have zones; after that, the
        zone of the entry's name, and the spelling is remembered in spelling_names (at most max_spelling_names
        entries; emptied when full), so that the names that code that is not restricted adds are bounded by the
        entries of the zoneinfo directory and the limit, whatever names data gives

        @param region the spelling
        @param entry the name of the entry that it reaches
        @param data the data of the file
        @param sbuf the status of the file
        @param primary_name the name of the zone of the file's data
        @param label the description of the region for errors in its data
        @param xsink for the exception if the zone cannot be loaded

        @return the zone or nullptr if an exception was raised
    */
    DLLLOCAL const AbstractQoreZoneInfo* loadSpelling(const char* region, const std::string& entry,
            const std::string& data, const struct stat& sbuf, const std::string& primary_name, const char* label,
            ExceptionSink* xsink);

    //! finds or loads the zoneinfo file at the given absolute path; the lock must not be held
    /** Only code that is not restricted loads paths.  The file is opened at exactly this path without blocking and
        must be a regular file; the canonical path of the open file is determined from its descriptor (and verified to
        name it) and checked against the policy of the calling code, as the open can reach another file than the
        checked path named.  The file is read without the lock; its zone is cached by the path as given and used only
        with the same file and data (device, inode and SHA-256 of the data), so a reused inode or changed data never
        gets another file's zone

        @param name the path as given, for error messages and the name of the zone
        @param path the absolute path
        @param xsink an exception is raised here if the file cannot be loaded
    */
    DLLLOCAL const AbstractQoreZoneInfo* loadPath(const char* name, const std::string& path, ExceptionSink* xsink,
            const SandboxTzCharge* charge = nullptr);

    //! checks the path against the file-system policy of the calling code; errors name the path as given
    DLLLOCAL static int checkPathPolicy(const char* name, const std::string& path, ExceptionSink* xsink);
#endif

public:
    DLLLOCAL QoreTimeZoneManager();

    DLLLOCAL ~QoreTimeZoneManager() {
        for (tzmap_t::iterator i = tzmap.begin(), e = tzmap.end(); i != e; ++i) {
            delete i->second;
        }
#ifndef _Q_WINDOWS
        for (auto& i : region_aliases) {
            delete i.second.zone;
        }
        for (auto& i : path_aliases) {
            delete i.second.zone;
        }
        for (auto* i : retired_zones) {
            delete i;
        }
        for (auto& i : identity_map) {
            delete i.second;
        }
#endif

        for (tzomap_t::iterator i = tzo_std_map.begin(), e = tzo_std_map.end(); i != e; ++i) {
            //printd(0, "QoreTimeZoneManager::~QoreTimeZoneManager() deleting %d: %s\n", i->first, i->second->getRegionName());
            delete i->second;
        }

        for (tzomap_t::iterator i = tzomap.begin(), e = tzomap.end(); i != e; ++i) {
            delete i->second;
        }
    }

    DLLLOCAL AbstractQoreZoneInfo* getZone(const char* name) {
        QoreAutoRWReadLocker al(rwl);
        tzmap_t::iterator i = tzmap.find(name);
        return i == tzmap.end() ? 0 : i->second;
    }

    DLLLOCAL const QoreOffsetZoneInfo* findCreateOffsetZone(int seconds_east);
    DLLLOCAL const QoreOffsetZoneInfo* findCreateOffsetZone(const char* offset, ExceptionSink *xsink = 0);

    //! Returns the zone for a UTC offset that code gives as a number
    /** @param seconds_east the offset; its range is checked before it is converted to \c int
        @param xsink TZINFO-ERROR is raised here if the offset is beyond QORE_MAX_UTC_OFFSET

        @return the zone; nullptr for UTC or if an exception was raised
    */
    DLLLOCAL const QoreOffsetZoneInfo* findCreateCheckedOffsetZone(int64 seconds_east, ExceptionSink* xsink);

    //! Returns the zone for a UTC offset in serialized data
    /** @param seconds_east the offset; its range is checked before it is converted to \c int
        @param xsink DESERIALIZATION-ERROR is raised here if the offset is beyond QORE_MAX_DATA_UTC_OFFSET

        @return the zone; nullptr for UTC or if an exception was raised
    */
    DLLLOCAL const QoreOffsetZoneInfo* findCreateDataOffsetZone(int64 seconds_east, ExceptionSink* xsink);

    DLLLOCAL void init();

    DLLLOCAL const AbstractQoreZoneInfo* getLocalZoneInfo() const {
        return localtz;
    }

    DLLLOCAL const char* getLocalRegion() const {
        return localtzname.empty() ? nullptr : localtzname.c_str();
    }

    //! the maximum length of a region name in bytes; real region names are less than 40 bytes long
    static constexpr size_t MaxRegionNameLength = 255;

    //! the maximum number of spellings of regions whose canonical names are remembered for restricted code
    static constexpr size_t MaxRestrictedSpellings = 512;

    //! the maximum number of zones of region spellings (names that are not the name of the entry in the zoneinfo
    //! directory that they reach) that code that is not restricted creates; further spellings get the zone of the
    //! entry's name (qore#7592)
    static constexpr size_t MaxSpellingZones = 512;

    //! the maximum number of spellings beyond MaxSpellingZones whose entry names are remembered (qore#7592)
    static constexpr size_t MaxSpellingNames = 512;

#if defined(DEBUG) && !defined(_Q_WINDOWS)
    //! the sizes of the region name caches (a test hook)
    struct DbgRegionCacheStats {
        //! the number of region names with zones
        size_t region_names;
        //! the number of zones of spellings
        size_t spelling_zones;
        //! the number of spellings whose entry names are remembered
        size_t spelling_names;
        //! the number of spellings whose canonical names are remembered for restricted code
        size_t restricted_spellings;
        //! the number of zoneinfo files of regions opened
        uint64_t region_file_reads;
    };

    //! returns the sizes of the region name caches (a test hook)
    DLLLOCAL DbgRegionCacheStats dbgGetRegionCacheStats();

    //! sets the limits of the region spelling caches; 0 restores the default (a test hook)
    DLLLOCAL void dbgSetSpellingLimits(size_t zones, size_t names);

    //! sets the zoneinfo directory from which regions that are not cached are read (a test hook)
    /** Zones that are cached already keep their data.  Refused for restricted code (callerRestrictedForPaths()).

        @param dir an absolute path, or nullptr for the directory of the build (ZONEINFO_LOCATION)
        @param xsink for the exception if the directory cannot be set

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int dbgSetZoneinfoRoot(const char* dir, ExceptionSink* xsink);
#endif

    //! the maximum number of zones loaded from paths on Windows, where they are cached by the path
    static constexpr unsigned MaxPathZones = 16384;

    //! returns true if the code that calls the library is restricted
    /** Restricted code is code that a sandbox governs or whose parse options restrict a functional domain, in a
        Program that is not the host Program (one created with no Program running); the calling code is found past
        the code of modules, which acts for its caller (qore_caller_restricts_domain())
    */
    DLLLOCAL static bool callerRestricted();

    //! returns true if the code of the given Program is restricted (see callerRestricted())
    DLLLOCAL static bool programRestricted(QoreProgram* pgm);

    //! raises the error for a path that restricted code cannot load
    DLLLOCAL static void raiseRestrictedPath(const char* name, ExceptionSink* xsink);

    //! raises the error of raiseRestrictedPath() for a path string, showing it whole: a path with a NUL character is
    //! shown with each NUL character as \c "\x00" (as raiseUnknownRegion() shows a region), not cut at the first one
    DLLLOCAL static void raiseRestrictedPath(const QoreString& name, ExceptionSink* xsink);

    //! finds or loads the zone of a region name from data (deserialized dates and TimeZone objects, names that the
    //! C++ API find_create_timezone() gets from database drivers and imported files)
    /** As findLoadRegion(): restricted code gets the zone of the canonical name of the file reached, other code the
        zone named as given, so that its data round-trips
    */
    DLLLOCAL const AbstractQoreZoneInfo* findLoadDataRegion(const char* name, ExceptionSink* xsink);

    //! finds or loads a time zone region: a name in the zoneinfo database (ex: \c "Europe/Prague")
    /** For names that come from data (deserialized dates, imported files, database values, compiled literals) and for
        the C++ API (find_create_timezone()): a name is never loaded as a path.

        The name of the local zone returns the local zone without any file access, also if it is a path (a local
        time file that is not in a zoneinfo directory).  A region that is not cached is loaded by the runtime
        itself, not by the code that names it, so the file-system policy of a sandbox does not apply to its file
        (qore#7442); therefore only a canonical region name (see isRegionName()) is read, and only from a regular
        file that is reached from the zoneinfo directory component by component without leaving it (symbolic links
        are followed only inside of the directory); nothing else is accessed, and the file is read without the lock.
        Any other name, a refused name and a missing region raise the same \c TZINFO-ERROR (see
        raiseUnknownRegion()), which does not show whether a file exists.  Restricted code (see callerRestricted())
        gets the zone of the canonical name of the file reached, so the names that it adds are bounded by the files of
        the zoneinfo directory.  An empty name is UTC (\c nullptr, no exception).

        On Windows a name is a Windows time zone name or a zoneinfo region read from the registry; an absolute path
        is refused.

        @param name the region name
        @param xsink an exception is raised here if the region cannot be loaded

        @return the zone or \c nullptr for UTC or if an exception was raised
    */
    DLLLOCAL const AbstractQoreZoneInfo* findLoadRegion(const char* name, ExceptionSink* xsink);

    //! finds or loads a time zone region for the code of the given Program
    /** As findLoadRegion(), but whether the code is restricted is decided by \a pgm, not by the code that runs: for
        the \c %set-time-zone directive, which is processed while \a pgm is parsed by other code
    */
    DLLLOCAL const AbstractQoreZoneInfo* findLoadRegionForProgram(const char* name, QoreProgram* pgm,
            ExceptionSink* xsink);

    //! returns a zone that was loaded already by its exact name (a region, a path as given, or the local zone)
    /** No file is accessed and no restriction applies: for the time zone of a date literal in compiled code, which
        was loaded when the code was parsed
    */
    DLLLOCAL const AbstractQoreZoneInfo* findLoadedZone(const char* name);

    //! finds or loads a time zone region or a zoneinfo file given as a path by code
    /** For the region APIs (TimeZone::setRegion(), Program::setTimeZoneRegion()): a path (see isPathName()), also
        the path of the local zone, is loaded with findLoadRegionFromPath(), subject to the restrictions of the
        calling code; any other name with findLoadRegion()
    */
    DLLLOCAL const AbstractQoreZoneInfo* findLoadRegionOrPath(const char* name, ExceptionSink* xsink);

    //! returns the local zone if the name is its region name, otherwise \c nullptr
    DLLLOCAL const AbstractQoreZoneInfo* findLocalZone(const char* name) const;

    //! finds or loads a time zone from a zoneinfo file given as a path
    /** Restricted code (see callerRestricted()) cannot load a path: it raises \c ILLEGAL-FILESYSTEM-ACCESS before
        anything else.  For other code, a relative path is made absolute with the current directory; the absolute path
        is checked against \c PO_NO_FILESYSTEM and the file-system policy of the calling code, also for a zone that is
        cached already; errors name the path as given; then the file is loaded with loadPath(), never cached by a
        region name.  On Windows, the zone of a path is cached by its absolute path (at most MaxPathZones files).

        @param name the path
        @param xsink an exception is raised here if the path cannot be used or its file cannot be loaded
        @param pgm not nullptr for the \c %set-time-zone directive while the Program is parsed: the caller has checked
        that the Program is not restricted

        @return the zone or \c nullptr if an exception was raised
    */
    DLLLOCAL const AbstractQoreZoneInfo* findLoadRegionFromPath(const char* name, ExceptionSink* xsink,
            QoreProgram* pgm = nullptr);

    //! returns true if the name is a path: an absolute path or a name starting with \c "."
    DLLLOCAL static bool isPathName(const char* name);

    //! returns true if the string is a canonical time zone region name
    /** A canonical name is one or more components separated by single \c "/" characters, each component made of
        ASCII letters, digits, \c "_", \c "+" and \c "-" (ex: \c "Etc/GMT+5", \c "America/Port-au-Prince"); so it
        has no \c "." or \c ".." component, no leading, trailing or repeated \c "/", no backslash and no NUL
        character

        @param region the string
        @param len the length of \a region in bytes
    */
    DLLLOCAL static bool isRegionName(const char* region, size_t len);

    //! raises the error for a region that cannot be loaded: invalid, outside of the zoneinfo directory or missing
    /** The same error for all of them, so that it does not show whether a file exists
    */
    DLLLOCAL static void raiseUnknownRegion(const char* region, ExceptionSink* xsink);

    //! raises the error of raiseUnknownRegion() for a region string, showing each NUL character as \c "\x00" and
    //! each backslash doubled
    DLLLOCAL static void raiseUnknownRegion(const QoreString& region, ExceptionSink* xsink);

    //! finds or loads the zone of a region name from data, such as a deserialized date or TimeZone object
    /** Data never opens a path: the region name of the local zone returns the local zone without file access, a
        canonical region name is loaded with findLoadDataRegion(), and any other name, a path or one with a NUL
        character raises the error of raiseUnknownRegion(); an empty name is UTC.  Exactly the name
        \c "/etc/localtime", which Qore 2.2 wrote for the local zone of a host without a named zone, is the local zone
        of the reading process, also without file access (qore#10039)

        @param region the name from the data
        @param xsink an exception is raised here if the zone cannot be found or loaded

        @return the zone or \c nullptr for UTC or if an exception was raised
    */
    DLLLOCAL const AbstractQoreZoneInfo* findDataRegion(const QoreString& region, ExceptionSink* xsink);

    //! checks a region name or zoneinfo file path given as a string before it is passed to findLoadRegion*()
    /** A region or path with a NUL character would be cut at the NUL character and load another zoneinfo file; a
        region (a name under the zoneinfo directory, as opposed to a path) with a \c ".." or empty path component or
        a backslash could name a file outside of the zoneinfo directory; a path with a NUL character raises
        \c TZINFO-ERROR, a region in these cases the error of raiseUnknownRegion()

        @param region the region name or path
        @param is_path true if \a region is loaded as a path (findLoadRegionFromPath()), false if it is loaded as a
        region under the zoneinfo directory (findLoadRegion())
        @param xsink the exception is raised here

        @return 0 if the region can be loaded, -1 if an exception was raised
    */
    DLLLOCAL static int checkRegion(const QoreString& region, bool is_path, ExceptionSink* xsink);
};

DLLLOCAL extern QoreTimeZoneManager& QTZM;

#endif
