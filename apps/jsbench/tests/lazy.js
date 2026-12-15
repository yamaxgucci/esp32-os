// Lazy compilation: every case prints one line; the output with /l0 and
// with lazy compilation on must be identical, and must end "lazy: 0 failed".
var fails = 0, n = 0;
function check(name, got, want) {
    n++;
    if (got !== want) {
        fails++;
        console.log("FAIL " + name + ": got " + got + ", want " + want);
    }
}

// 1. closure over parent locals, read and write, declared after use (hoisting)
function counter() {
    function inc() {
        // padding so the body is long enough to be skipped .....................
        count = count + step;
        return count;
    }
    var count = 10, step = 2;
    return inc;
}
var c1 = counter();
c1(); check("closure write", c1(), 14);

// 2. grandparent capture through a lazy middle function
function outer(a) {
    var b = a * 2;
    return function middle(c) {
        // padding padding padding padding padding padding padding padding ....
        return function inner(d) {
            // padding padding padding padding padding padding padding padding
            return a + b + c + d;
        };
    };
}
check("three levels", outer(1)(10)(100), 113);

// 3. arrow: this and arguments of the enclosing function
function Obj(v) {
    this.v = v;
    this.get = () => {
        // padding padding padding padding padding padding padding padding ....
        return this.v + arguments.length;
    };
}
check("arrow this/arguments", new Obj(5, 6, 7).get(), 8);

// 4. recursion by name (named function expression)
var fact = function f(k) {
    // padding padding padding padding padding padding padding padding padding
    return k <= 1 ? 1 : k * f(k - 1);
};
check("named recursion", fact(10), 3628800);

// 5. functions created in a loop: one stub, many closures; compile once
var fns = [];
for (let i = 0; i < 5; i++) {
    fns.push(function () {
        // padding padding padding padding padding padding padding padding ....
        return i * i;
    });
}
check("loop closures", fns.map(function (g) { return g(); }).join(","), "0,1,4,9,16");

// 6. a closure created after its stub was compiled shares the code
function makeAdder(x) {
    return function (y) {
        // padding padding padding padding padding padding padding padding ....
        return x + y;
    };
}
var add1 = makeAdder(1), add2;
add1(0);
add2 = makeAdder(2);
check("after compile", add1(1) + add2(2), 6);

// 7. generator
function* gen(limit) {
    // padding padding padding padding padding padding padding padding padding
    for (var j = 0; j < limit; j++) yield j * 10;
}
check("generator", Array.from(gen(4)).join(","), "0,10,20,30");

// 8. async function and promise jobs
var asyncResult = "";
async function later(v) {
    // padding padding padding padding padding padding padding padding padding
    await null;
    asyncResult += v;
    return v;
}
later("a").then(function () { asyncResult += "b"; });

// 9. let TDZ through a closure
function tdz() {
    function peek() {
        // padding padding padding padding padding padding padding padding ....
        return typeof value === "undefined" ? "undef" : value;
    }
    var before;
    try { before = peek(); } catch (e) { before = e.name; }
    let value = 7;
    return before + "/" + peek();
}
check("tdz", tdz(), "ReferenceError/7");

// 10. strict mode inherited by a lazy child
function strictParent() {
    "use strict";
    return function () {
        // padding padding padding padding padding padding padding padding ....
        return this === undefined;
    }();
}
check("strict inherited", strictParent(), true);

// 11. sloppy child: this is the global object
var sloppy = function () {
    // padding padding padding padding padding padding padding padding padding
    return typeof this;
}();
check("sloppy this", sloppy, "object");

// 12. a body with a template literal and a regexp
function textual(name) {
    var re = /a(b+)c/g, s = `x${name}y${ { k: 1 }.k }z`;
    // padding padding padding padding padding padding padding padding padding
    return s + "|" + "abbc abc".replace(re, function (m, g) { return g.length; });
}
check("template/regexp", textual("Q"), "xQy1z|2 1");

// 13. length and name of a stub before its first call
function params(a, b, c) {
    // padding padding padding padding padding padding padding padding padding
    return a + b + c;
}
check("length before call", params.length + params.name, "3params");

// 14. arguments object of a lazy normal function, and default-free rest
function rest(first, ...more) {
    // padding padding padding padding padding padding padding padding padding
    return first + ":" + more.length + ":" + arguments.length;
}
check("rest/arguments", rest(1, 2, 3), "1:2:3");

// 15. a global assigned from inside a lazy function
function setGlobal() {
    // padding padding padding padding padding padding padding padding padding
    globalFromLazy = 42;
}
setGlobal();
check("global write", globalFromLazy, 42);

// 16. shadowing: a local with the same name as an outer variable
var shadow = "outer";
function shadowing() {
    var shadow = "inner";
    // padding padding padding padding padding padding padding padding padding
    return shadow;
}
check("shadowing", shadowing() + shadow, "innerouter");

// 17. mutual recursion between two lazy declarations
function isEven(k) {
    // padding padding padding padding padding padding padding padding padding
    return k === 0 ? true : isOdd(k - 1);
}
function isOdd(k) {
    // padding padding padding padding padding padding padding padding padding
    return k === 0 ? false : isEven(k - 1);
}
check("mutual recursion", isEven(20) && isOdd(7), true);

// 18. an exception from inside a lazily compiled function keeps working
function thrower() {
    // padding padding padding padding padding padding padding padding padding
    throw new TypeError("boom");
}
var caught;
try { thrower(); } catch (e) { caught = e.message; }
check("throw", caught, "boom");

// 19. closures captured by object methods-in-literal (method itself eager)
var objm = {
    base: 3,
    mul(k) {
        var self = this;
        return [1, 2].map(function (v) {
            // padding padding padding padding padding padding padding padding
            return v * k * self.base;
        }).join("+");
    }
};
check("method + lazy callback", objm.mul(2), "6+12");

// 20. class with a lazy helper inside a method
class Shape {
    constructor(w) { this.w = w; }
    area() {
        var w = this.w;
        function sq() {
            // padding padding padding padding padding padding padding padding
            return w * w;
        }
        return sq();
    }
}
check("class helper", new Shape(9).area(), 81);

Promise.resolve().then(function () {}).then(function () {
    check("async", asyncResult, "ab");
    console.log("lazy: " + fails + " failed of " + n);
});
