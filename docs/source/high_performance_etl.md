# High Performance ETL {#high_performance_etl}

@htmlonly
<script>
  // Keep old links to the record mapping and binding examples working.
  if (location.hash === '#typed_record_reads' || location.hash === '#binding_header_names')
    location.replace('customizing_reflection.html' + location.hash);
  else if (location.hash === '#bound_column_reads')
    location.replace('csv_tuning.html' + location.hash);
</script>
@endhtmlonly

You've got a payroll export to clean up. Some IDs appear twice, a few
salaries need correcting and half the departments have their own way
of spelling `NULL`. How much of the file do you need in memory?

- If the work spans rows, [index the table by key](@ref dataframe_keys).
  That lets you catch duplicates even if they're a million rows apart.
- If each batch stands on its own, [edit one batch at a time](@ref etl_batches).
- If you just need totals or counts, [keep one running summary per column](@ref etl_summaries).

For help picking a reader and setting the parser's worker count, see
[Choosing a read API and tuning the parser](@ref csv_tuning).

## Keyed DataFrames and grouping {#dataframe_keys}

A keyed frame lets you look up or edit a row by an identifier. In an
integer-keyed frame, `employees[12345]` looks up an employee ID and
`employees.at(0)` selects the first row by position.

```cpp
csv::DataFrameOptions options;
options.set_key_column("employee_id")
       .set_duplicate_key_policy(csv::DataFrameOptions::DuplicateKeyPolicy::KEEP_FIRST);
csv::DataFrame<int> employees("employees.csv", options);
if (employees.contains(12345)) {
    employees[12345]["salary"] = "95000";
}
```

The default duplicate-key policy is `OVERWRITE`. Use `KEEP_FIRST` to retain
the first row or `THROW` to report duplicates.

By default, a missing or invalid key is an error. With
`options.set_throw_on_missing_key(false)` the row gets a default key
(`0` for `int`). Watch out if zero is a real employee ID. With `OVERWRITE`,
a later row with a blank ID can replace that employee.

You can also supply a function that derives a key from multiple columns.
Here a two-letter location code and an employee ID together identify a row.

```cpp
csv::CSVReader reader("employees.csv");
csv::DataFrame<std::string> by_location(reader, [](const csv::CSVRow& row) {
    return row["location_code"].get<std::string>() + row["employee_id"].get<std::string>();
});
auto department = by_location["NY12345"]["department"].get<std::string>();
```

`group_by()` returns row positions for each group. Read the current values
through `at()` so edits are included in the totals.

```cpp
for (const auto& group : employees.group_by("department")) {
    double total = 0;
    for (auto index : group.second) {
        total += employees.at(index)["salary"].get<double>();
    }
    std::cout << group.first << ' ' << total << '\n';
}
```

To group by a computed value in C++11, pass a lambda with the frame's row type.

```cpp
auto salary_bands = employees.group_by([](csv::DataFrame<int>::row_type row) {
    return row["salary"].get<double>() < 50000 ? 0 : 1;
});
```

### Analyze edited columns in parallel

Say a smaller export has three columns, `id,name,value`. Here we keep
the first row for each ID, correct two cells, then collect the first
nonempty value and a count for each column. The summaries see the edits.
These examples use `using namespace csv;` and an open `CSVReader reader`.

\snippet{trimleft} tests/data_frame/test_data_frame_etl.cpp Summarize edited columns

With threading enabled, this schedules three column tasks on two workers.
`DataFrameExecutor` runs the loop on the caller if there is at most one
worker or the number of tasks is at most the worker count. Giving the
executor a worker for every column can leave the whole pool idle.

## Edit one batch at a time {#etl_batches}

If the file is bigger than RAM, keep only the rows you're working on.
This loop hands each batch to a temporary frame, including the final
batch if it's shorter than 50,000 rows.

```cpp
std::vector<csv::CSVRow> rows;
while (reader.read_chunk(rows, 50000)) {
    csv::DataFrame<> batch(std::move(rows));
    // Clean up this batch, then write out the result.
}
```

Suppose the columns are `id,name,title,responsibilities`. In this sample
batch of ten employees, we need three corrections. We also want `NULL`,
`n/a`, `na` and `none` to come out as empty strings. Here's the body of
the loop for that batch.

\snippet{trimleft} tests/data_frame/test_data_frame_etl.cpp High Performance ETL Batch Bridge Example

The three assignments change the frame. The normalized strings go into
`coalesced`, one vector per selected column. Writing `batch` at this point
would include the three corrections and keep the other spellings of
`NULL`. For a cleaned export, write the normalized values with a
[CSV writer](@ref csv_writing_guide).

This example selects two columns, so the executor runs them on the
caller. For repeated batches, create the executor outside the loop to
reuse its workers. Match corrections by ID if their positions can change.

## Keep a running summary per column {#etl_summaries}

For an import report, you can skip the manual loop.
`csv::chunk_parallel_apply()` reads a batch, wraps it in a temporary
frame and passes each column its own state object. The next batch
continues with the same state. Here the batch size is two so that
even a three-row file exercises the handoff.

\snippet{trimleft} tests/data_frame/test_data_frame_etl.cpp Chunked Column Summary

Omit the last argument for the default 50,000 rows. To reuse an executor,
pass it immediately after `reader`. If you need just a few columns, use
`batch.column_parallel_apply()` with a list of column indices as above.
For type inference alone, use `csv::csv_data_types(reader)`.

## Share work safely

Keep one consumer on the reader. The parser workers and the DataFrame
executor have separate thread counts. Leave room for both when
[tuning the parser](@ref input_budgets).

Give every column its own output. Keep column views inside the callback
and copy any strings you need after the batch is gone. Workers can also
edit individual cells. Row-level locks protect sparse edits, but two
workers writing the same cell won't give you a predictable winner.
Wait for the callbacks to finish before inserting or erasing rows or
columns, moving the frame or writing the result.
