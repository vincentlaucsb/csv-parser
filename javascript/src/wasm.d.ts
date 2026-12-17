declare module '*.mjs' {
    interface Module {
        HEAPU8: Uint8Array<ArrayBuffer>;
        _malloc(bytes: number): number;
        _free(address: number): void;
        _convert_offsets(data: number, bytes: number, ends: number, fields: number, toBytes: boolean): boolean;
        _predict(data: number, bytes: number, delimiter: number, quote: number): number;
        _worker_offsets(data: number, bytes: number, ends: number, fields: number): boolean;
        _scan(data: number, bytes: number, delimiter: number, quote: number, typed: number, header: boolean,
              overlap?: number): number;
        _begin_write(): void;
        _write_batch(data: number, ends: number, widths: number, rows: number, bytes: number,
                     delimiter: number, quote: number): void;
        _written(): number;
        _written_size(): number;
    }
    export default function initialize(): Promise<Module>;
}
