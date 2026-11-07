// TypeScript sample: declarations, generics, decorators, unions.
interface Point<T = number> {
    readonly x: T;
    y?: T;
}

type Handler = (event: string, ...args: unknown[]) => Promise<void>;

@sealed
export class Repository<T extends { id: string }> {
    private readonly items = new Map<string, T>();
    constructor(public readonly name: string) {}

    async add(item: T): Promise<T> {
        this.items.set(item.id, item);
        return item;
    }

    get size(): number { return this.items.size; }
}

const enum Color { Red = 0, Green = 1, Blue = 2 }
let value: string | number = Color.Red;
const fn = async <T,>(x: T): Promise<T> => x;
const re = /ab+c/gi;
