---
hide-toc: true
---

# CSV viewer and editor

<a class="js-primary" href="../web-viewer/">Open Quail CSV</a>

Give Quail your biggest CSV. Jump to a row, fix a typo and save a copy.
The file stays on your device.

## Open a file or start fresh

Drop a CSV, TSV or pipe-delimited file anywhere in the app. Quail guesses
the delimiter and header. If the first row is data, choose **File settings →
No header** and reload. Got comments up top? Choose the row with your
column names instead.

**New** starts a blank sheet. Pick the size and type any column names
in the first row.

## Find a cell

Scroll down through rows or sideways through columns. The headings and
row numbers stay in sight. **Go to row** (Ctrl+G) takes you to any row
Quail has indexed, even while it’s reading the rest of the file.

Use the arrow keys to move one cell at a time, or Page Up and Page Down
to move a screen at a time. Ctrl+Home takes you to the first cell.
Ctrl+End takes you to the bottom right of the indexed data.

## Edit and save

You can scroll and copy cells while Quail builds the index. Once it's
ready, double-click a cell or press Enter to edit.
On a phone, tap a cell and then the pencil above the sheet. Shift+Enter
adds a line inside the cell. Esc cancels the edit. You can copy and
paste one cell at a time. Undo and redo take you back to the cell
you changed, even if you’ve scrolled miles away.

Quail keeps values as text. `007` stays `007`. Use **Save a copy** to
download the whole sheet. Check that your browser finished the download,
then click **Mark as saved**. If you cancel, Quail keeps your edits and
reminds you before you close the sheet. Leave the original file in place
until you're done. Quail still reads unchanged rows from it.

## Take it offline

Open the app once while connected and wait for **Offline ready**. You
can bookmark it or use **Install** to put it on your desktop or home
screen. If your browser clears site data, visit again while online.
Only the app is cached. Open your saved file to pick up where you left off.

## How big?

The <a href="../indexed_editor.html">C++ indexed editor</a> keeps a small
entry per row and reads the rows around your screen. Use UTF-8 files under
4 GiB with records under 10 MB. Keep your edits within those limits if
you want to reopen the copy in Quail. Your browser still needs room for
the index and edits.

Curious what those columns look like as numbers or JSON? Try the
[playground](playground.md).
