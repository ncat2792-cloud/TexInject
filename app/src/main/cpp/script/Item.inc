R"JS(
    const present = (value, label) => {
        if (value == null) throw Error(label + "_unavailable");
        return value;
    };
    class ItemStack {
        #item;
        constructor() { this.#item = null; }
        static from(row) {
            const stack = new ItemStack();
            stack.#item = row ? {...row} : null;
            return stack;
        }
        isNull() { return !this.#item; }
        getIdentifier() { return this.#item?.id ?? ""; }
        getName() { return this.#item ? api.getItemDisplayName(this.#item.id, this.#item.aux) || this.#item.id : ""; }
        getId() { return this.#item ? present(this.#item.numericId, "numeric_id") : 0; }
        getNetId() { return present(this.#item?.networkId, "network_stack_id"); }
        getDamage() { return this.#item ? present(this.#item.damage, "item_damage") : 0; }
        getMaxDamage() { return this.#item ? present(this.#item.maxDamage, "item_max_damage") : 0; }
        getRemainingDurability() { return this.getMaxDamage() - this.getDamage(); }
        getAux() { return this.#item?.aux ?? 0; }
        setAux(value) { integer(value, 0, 65535); if (this.#item) this.#item.aux = value; }
        getCount() { return this.#item?.count ?? 0; }
        setCount(value) {
            integer(value, 0, 255);
            if (!value) this.setNull();
            else if (this.#item) this.#item.count = value;
        }
        setNull() { this.#item = null; }
        toString() { return this.isNull() ? "(empty)" : this.getIdentifier() + " × " + this.getCount(); }
        toDebugString() { return JSON.stringify(this.#item); }
    }
)JS"
