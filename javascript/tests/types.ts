import { createCSV, type Value, type ParseOptions } from 'quail-csv';
import { createCSV as single } from 'quail-csv/single';
import { openDocument, openDataFrame, type Document, type IndexedDataFrame } from 'quail-csv/editor';
const openLegacy: typeof openDocument = openDataFrame;
const doc: Document = await openLegacy('code\n007');
const frame: IndexedDataFrame = doc;
const page: string[][] = frame.readRows(0, 500);
const bytesRemaining: number = doc.sourceBytes - doc.indexedBytes;
const preparing = doc.prepareSaveAsync();
const phase: 'indexing' | 'writing' | 'reindexing' | undefined = doc.saveProgress?.phase;
(await preparing).finish(false);
// @ts-expect-error Editing preserves lexical values
frame.setCell(0, 0, 7);
frame.dispose();
const standalone: typeof createCSV = single;

const csv = await createCSV();
const strings: string[][] = csv.parse('x,y');
const records: Record<string, string>[] = csv.parse(new ArrayBuffer(0), { header: true });
const mixed: Value[][] = csv.parse(new Uint8Array(), { dynamicTyping: true });
const compatible: Value[][] = csv.parse('', { dynamicTyping: 'papaparse' });
const custom: Value[][] = csv.parse('', { dynamicTyping: { number: { largeIntegers: 'bigint' } } });
csv.unparse([[12345678901234567890n]]);
// @ts-expect-error even the empty object enables native conversion
const nativeStrings: string[][] = csv.parse('', { dynamicTyping: {} });
// @ts-expect-error compatibility is selected directly
csv.parse('', { dynamicTyping: { preset: 'papaparse' } });
// @ts-expect-error only supported large-integer policies are accepted
csv.parse('', { dynamicTyping: { number: { largeIntegers: 'auto' } } });
declare const file: File;
const pending: Promise<string[][]> = csv.parse(file);
const pathRows: Promise<string[][]> = csv.parseFile('records.csv');
const pathRecords: Promise<Record<string, Value>[]> = csv.parseFile(new URL('file:///tmp/records.csv'),
    { header: true, dynamicTyping: true, workers: 2 });
// @ts-expect-error paths and file URLs only
csv.parseFile(new Uint8Array());
const fileRecords: Record<string, Value>[] = await csv.parse(file, { workers: 2, dynamicTyping: true, header: true });
const blobRows: string[][] = await csv.parse(new Blob(), { workers: 1 });
csv.dispose();
// @ts-expect-error worker selection is specific to file inputs
csv.parse('text', { header: true, workers: 4 });
// @ts-expect-error file parsing is asynchronous
const immediate: string[][] = csv.parse(file);
// @ts-expect-error worker count must be a number
csv.parse(file, { workers: '4' });
const objects: Record<string, Value>[] = csv.parse('', { header: true, dynamicTyping: true });
declare const flags: ParseOptions;
const rows: Value[][] | Record<string, Value>[] = csv.parse('', flags);
const text: string = csv.unparse(rows);
const blob: Blob = csv.toBlob(objects);
declare const handle: FileSystemFileHandle;
await csv.writeTo(handle, records);
// @ts-expect-error typed values are not necessarily strings
const wrong: string[][] = csv.parse('', { dynamicTyping: true });
// @ts-expect-error objects are not arrays
const arrays: Value[][] = csv.parse('', { header: true });
// @ts-expect-error column inference is unsupported
csv.parse('', { dynamicTyping: { id: true } });
