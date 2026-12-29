# Writing for csv-parser

Write like you're showing a friend what you built. If you wouldn't say
it out loud, try again. That goes for a one-line comment just as much
as the README.

## Keep the good bits

“Small bird. Big files.” stays. So does the bit about murdering
`malloc()` and your cache. A little personality goes a long way.
Don't make up a joke to meet a quota.

When you update an example, fix the prose that the change makes wrong.
Leave the rest alone. Read the previous version before replacing a line
that sounds unusually specific or funny. Someone probably meant it.

## Give readers something they can use

Start with the thing they're trying to do. Show the shortest example
that works. Put the gotcha where they're about to hit it.

> No header? Pass `csv::CSVFormat().no_header()` or you'll lose the
> first row.

That's enough. The details of header detection belong in the guide.

## Let the chart do its job

“csv-parser is fast on small files, too.” Now readers know why there's
a 30-row file in a gallery full of gigabytes.

Tell them what the chart can't show. Did both readers build the same
vector? Did a faster one round a price incorrectly? Say so. Keep
measurements accessible in alt text or a table, and link the raw data
and reproduction steps. Skip the play-by-play.

## Leave a clue for the next person

A comment earns its keep when it explains a surprising choice, an
ownership rule or a bug that looks tempting to reintroduce.

```cpp
// A quoted newline is still part of the field.
```

One line can do the job. A tricky handoff between parser threads might
take a paragraph. Keep the hard-won details, including the ones that
explain why the obvious shortcut breaks. Follow the
[comment rules](AGENTS.md#rules-for-comments) when editing existing code.

Read it back once. If the last sentence just repeats the first, cut it.
