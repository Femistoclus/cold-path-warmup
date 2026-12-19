function trim(value) {
    sub(/^[[:space:]]+/, "", value)
    sub(/[[:space:]]+$/, "", value)
    return value
}

function fail(message) {
    print message
    failed = 1
}

BEGIN {
    FS = ";"
    offset = (interval_ms != 0)
}

FNR == NR {
    expected[$0] = 1
    next
}

/^[[:space:]]*#/ || /^[[:space:]]*$/ { next }

{
    value = trim($(1 + offset))
    event = trim($(3 + offset))
    runtime = trim($(4 + offset))
    coverage = trim($(5 + offset))
    time = offset ? trim($1) : "total"
    if (event == "")
        next

    sub(/:u$/, "", event)
    sub(/\/u?$/, "", event)
    had_events = 1
    intervals[time] = 1
    if (!(event in expected)) {
        fail("Unexpected event " event " at " time "; on hybrid CPUs select an explicit core PMU.")
        next
    }
    if (++seen[time, event] != 1) {
        fail("Duplicate result for " event " at " time ".")
        next
    }
    if (value !~ /^[0-9]+([.][0-9]+)?$/) {
        fail(event " at " time ": " value)
    } else if (runtime !~ /^[0-9]+([.][0-9]+)?$/ || runtime + 0 <= 0) {
        fail(event " at " time ": no positive counter runtime.")
    } else if (coverage !~ /^[0-9]+([.][0-9]+)?$/ || coverage + 0 != 100) {
        fail(event " at " time ": expected 100% counter coverage (as reported), got " coverage ".")
    }
}

END {
    if (!had_events)
        fail("No event rows in perf output.")
    for (time in intervals)
        for (event in expected)
            if (!seen[time, event])
                fail("Missing result for " event " at " time ".")
    if (failed)
        exit 1
    print "All requested events have positive runtime and report 100% coverage."
}
