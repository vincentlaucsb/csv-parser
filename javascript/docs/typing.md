# Dynamic typing

By default every field is a string. Set `dynamicTyping: true` for Quail CSV
type inference, or `dynamicTyping: 'papaparse'` to use Papa Parse 5.7.2
rules. Quail infers each cell's type independently. Header keys stay strings.

```js
const text = 'code,paid,total\n0007,True,12.50\n0008,false,';
csv.parse(text, { header: true, dynamicTyping: true });
// [{ code: 7, paid: true, total: 12.5 }, { code: 8, paid: false, total: null }]
```

## Compare modes

| Field text | Quail CSV rules (`true`) | Papa Parse rules (`'papaparse'`) |
| --- | --- | --- |
| Empty field or `""` | `null` | `null` |
| Spaces only | `null` | Original string |
| `TRUE` or `false` | Boolean | Boolean |
| `True` | `true` | `'True'` |
| `00123` or `1.25e2` | `123` or `125` | `123` or `125` |
| `+42` or `0xFF` | `42` or `255` | Original string |
| `9007199254740992` | Original string | Original string |
| `2026-01-15` | `Date` at UTC midnight | Original string |
| `2026-01-15T14:30:00Z` | `Date` | `Date` |

Quail CSV dates use the parser's unsigned Unix millisecond range. Dates
before 1970 and invalid calendar dates stay strings. Papa Parse accepts
numbers strictly between −2⁵³ and 2⁵³ and uses JavaScript date construction
for matching timestamps. This can normalize invalid dates or produce an
invalid `Date`. The compatibility setting affects only field conversion.

## Keep identifiers intact

An options object starts with Quail CSV's defaults. Override only what you
need. These settings preserve a padded code, convert a count to a number
and keep an exact integer beyond JavaScript's safe range.

```js
const rows = csv.parse('zip,count,id\n02108,12,9007199254740993', {
  header: true,
  dynamicTyping: {
    number: { preserveLeadingZeros: true, largeIntegers: 'bigint' },
    date: false,
  },
});
// [{ zip: '02108', count: 12, id: 9007199254740993n }]
```

| Option | Default | What it controls |
| --- | --- | --- |
| `number` | `true` | Use `false` to keep numbers as text or pass the options below. |
| `boolean` | `true` | Recognize true and false regardless of case. |
| `date` | `true` | Convert recognized dates and timestamps to `Date`. |
| `empty` | `'null'` | Use `'string'` to keep empty fields and whitespace as written. |

### Number options

`number: true` and `number: {}` are equivalent.

| Option | Default | What it controls |
| --- | --- | --- |
| `preserveLeadingZeros` | `false` | Keep padded decimal text like `007`, `-001.5` and `00e2`. Ordinary `0.5` still converts. |
| `hex` | `true` | Convert hexadecimal integers like `0xFF`. |
| `largeIntegers` | `'string'` | Keep unsafe integers as text, use `'bigint'` for exact values or `'number'` to allow rounding. |

The safe integer range is −(2⁵³ − 1) through 2⁵³ − 1. The large integer
policy applies to integer literals. Fractions and scientific notation
use floating point. For exact decimals or per-column rules, leave typing
off and convert the columns yourself.

The CSV writer emits bigints as decimal digits. For JSON use a replacer
like `JSON.stringify(rows, (_, x) => typeof x === 'bigint' ? String(x) : x)`.

Try **Typing modes** in the [playground](playground.md). Choose **Custom**
to adjust the rules and copy the resulting code.
