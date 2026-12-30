import { Virtualizer } from '@tanstack/virtual-core';

// A full-size sheet can exceed the browser's layout limit. Map the native
// track to the file and give TanStack a moving window of measurements.
const maxTravel = 8_000_000;
const windowSize = 4096;

function clamp(value, low, high) {
    return Math.max(low, Math.min(value, high));
}

export class ScrollAxis {
    position = 0;
    physical = 0;
    base = 0;

    constructor(viewport, horizontal, overscan) {
        this.viewport = viewport;
        this.horizontal = horizontal;
        this.overscan = overscan;
    }

    clear() {
        this.count = 0;
        this.unmount?.();
        this.virtualizer = this.unmount = this.notifyRect = this.notifyOffset = null;
        this.position = this.physical = this.base = 0;
    }

    resize(count, size, available) {
        const previous = this.position;
        const length = Math.min(count, windowSize);
        const rebuild = this.virtualizer?.options.count !== length || this.size !== size;
        this.count = count;
        this.size = size;
        this.available = Math.max(1, available);
        this.end = Math.max(0, count * size - this.available);
        this.travel = Math.min(this.end, maxTravel);
        if (rebuild) {
            this.unmount?.();
            this.base = 0;
            // Both axes share one scroll listener and one ResizeObserver.
            // Feed the offsets relative to the current measurement window.
            this.virtualizer = new Virtualizer({
                count: length,
                horizontal: this.horizontal,
                overscan: this.overscan,
                getScrollElement: () => this.viewport,
                estimateSize: () => size,
                initialOffset: 0,
                observeElementRect: (_, notify) => { this.notifyRect = notify; },
                observeElementOffset: (_, notify) => { this.notifyOffset = notify; },
                scrollToFn: (offset, { adjustments = 0 }) => this.notifyOffset(offset + adjustments, false),
            });
            this.unmount = this.virtualizer._didMount();
            this.virtualizer._willUpdate();
        }
        this.notifyRect(this.horizontal ? { width: this.available, height: 1 }
            : { height: this.available, width: 1 });
        this.seek(previous);
    }

    seek(position) {
        this.position = clamp(position, 0, this.end);
        this.physical = this.position;
        if (this.end > this.travel) {
            // Leave room at either end for a few ordinary wheel ticks.
            const margin = 2048;
            this.physical = Math.round(clamp(this.position * this.travel / this.end,
                Math.min(margin, this.position),
                this.travel - Math.min(margin, this.end - this.position)));
        }
        // Recenter only near an edge. Uniform sizes let us reuse the same
        // TanStack measurements when a jump crosses millions of rows.
        const local = this.position / this.size - this.base;
        if (local < windowSize / 4 || local > windowSize * 3 / 4) {
            this.base = clamp(Math.floor(this.position / this.size) - windowSize / 2,
                0, Math.max(0, this.count - windowSize));
        }
        this.notifyOffset(this.position - this.base * this.size, false);
        this.items = this.virtualizer.getVirtualItems();
        const { startIndex, endIndex } = this.virtualizer.range;
        this.first = this.base + startIndex;
        this.after = this.base + endIndex + 1;
        this.start = this.base + this.items[0].index;
        this.stop = this.base + this.items.at(-1).index + 1;
    }

    scroll(offset) {
        const pixel = clamp(Math.round(offset), 0, this.travel);
        const delta = pixel - this.physical;
        if (!delta) return;
        if (!pixel || pixel === this.travel || Math.abs(delta) > this.available) {
            this.seek(Math.round(pixel * this.end / this.travel));
        } else {
            this.seek(this.position + delta);
        }
    }

    reveal(index) {
        const start = index * this.size;
        const last = start + Math.min(this.available, this.size) - this.available;
        this.seek(clamp(this.position, last, start));
    }

    get offset() {
        return this.items[0].start + this.base * this.size - this.position + this.physical;
    }

    // Fetch beyond the mounted cells to keep ordinary scrolling local.
    range(buffer) {
        const start = Math.max(0, this.start - buffer);
        const end = Math.min(this.count, this.stop + buffer);
        return { start, length: end - start };
    }

    covered(start, length) {
        return start <= this.start && start + length >= this.stop;
    }
}
