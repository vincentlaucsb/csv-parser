// The native checked methods return an empty string on success or a
// diagnostic. Queries with fallible results return the diagnostic in-band.
export interface EditorModule {
    FS: {
        writeFile(path: string, bytes: Uint8Array): void;
        readFile(path: string): Uint8Array<ArrayBuffer>;
        unlink(path: string): void;
    };
    openFrame(delimiter: number, quote: number, header: boolean): string;
    columns(): string[];
    availableRows(): number;
    indexedBytes(): number;
    sourceBytes(): number;
    complete(): boolean;
    advance(count: number): string;
    countRows(): number | string;
    readRows(offset: number, count: number): string[][] | string;
    setCell(row: number, column: number, value: string): string;
    insertRow(index: number, cells: readonly string[]): string;
    deleteRow(index: number): string;
    moveRow(from: number, to: number): string;
    swapRows(first: number, second: number): string;
    insertColumn(index: number, name: string, value: string): string;
    renameColumn(index: number, name: string): string;
    deleteColumn(index: number): string;
    saveCheckpoint?: (stage: number, completed: number, total: number) => boolean;
    prepare(asynchronous: false): string;
    prepare(asynchronous: true): string | Promise<string>;
    serialize(): string;
    outputPath(): string;
    finish(commit: boolean): void;
    closeFrame(): void;
}
export default function initialize(): Promise<EditorModule>;
