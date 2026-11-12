# bred4 markdown acceptance

Ручной пробник подсветки Markdown: fence-алиасы (включая specials), inline,
вложенность и краевые случаи. Открывать в bred4; эталон — VS Code
(markdown-basics). Каждая секция самодостаточна.

## 1. Headings

# H1
## H2
### H3
#### H4
##### H5
###### H6

Setext H1
=========

Setext H2
---------

## 2. Inline

Обычный текст: **bold**, __bold__, *italic*, _italic_, ***bold italic***,
~~strikethrough~~, `inline code`, `` `code with backticks` ``.

Escapes: \*not bold\*, \_not italic\_, \`not code\`; entities: &amp; &lt;
&#169;; autolink: <https://example.com>; email: <user@example.com>.

Links: [inline](https://example.com "title"), [reference][ref],
[shortcut][], [collapsed][], image: ![alt](image.png "img").

Footnote: [^note].

[ref]: https://example.com "ref"
[shortcut]: https://example.com
[collapsed]: https://example.com
[^note]: footnote body with **formatting**.

Hard break after two spaces  
second line; backslash break\
third line.

## 3. Blocks

> quote level 1
>
> > nested quote with **bold** and `code`
>
> - list in quote
> - item

- bullet
  - nested bullet
    1. ordered nested
    2. second
- [ ] task open
- [x] task done

1. one
2. two
   1. nested one
   2. nested two

| left | center | right |
|:-----|:------:|------:|
| a    | b      | c     |
| `x`  | **y**  | ~~z~~ |
| \|   | pipe   | \\    |

***

<div class="html-block">
  <span>block HTML</span>
</div>

Inline HTML: <kbd>Ctrl</kbd>+<kbd>C</kbd>, <br>, <span title="x">span</span>.

## 4. Fences: literal aliases

```json
{"a": 1}
```

```JSON
{"upper": true}
```

```yaml
k: v
```

```python
def f(x: str) -> str:
    return f"x={x}"
```

```C#
var x = 1;
```

```c++
int main() { return 0; }
```

```tsx
const x = <div />;
```

```markdown
# nested md
**bold**
```

```shell
echo shell
```

```sh
echo sh
```

```bash
echo bash
```

```js
let x = 1;
```

```javascript
let x = 1;
```

```jsx
const x = <div />;
```

```css
a { color: red; }
```

```html
<b>hi</b>
```

```xml
<a />
```

```sql
select 1;
```

```go
package main
```

```rust
fn main() {}
```

```powershell
Get-Item .
```

```bat
echo hi
```

```ini
[section]
k=v
```

```diff
+added
-removed
```

```text
plain text
```

## 5. Fences: special aliases

```css.erb
a {}
```

```cssXerb
a {}
```

```coffee.erb
x = 1
```

```Berksfile.lock
source "x"
```

```BerksfileXlock
source "x"
```

```.textmate_init
export X=1
```

```{.python3}
x = 1
```

```{.jsx}
const x = 1;
```

```{.bash_extra}
echo hi
```

```{.r3}
x <- 1
```

```{.python}
x = 1
```

`{.python}` has no character for `.+?` before `}`, so this fence is unknown,
not Python. The same holds for `{.r}`.

## 6. Fences: attributes and tails

```json {.foo bar}
{"a": 1}
```

```js title="x"
let x = 1;
```

```python:foo
x = 1
```

```css,foo
a {}
```

```yaml?x
k: v
```

```json `bad`
not a fence: the backtick in the tail makes the line a paragraph

## 7. Fences: delimiters and indentation

  ```rust
  fn main() {}
  ```

~~~yaml
k: v
~~~

```
~~~ inside backticks is text
```

~~~text
``` inside tildes is text
~~~

````markdown
# nested markdown fence
```python
print(1)
```
````

```unknownlang
unknown body
```

```
no language
```

## 8. Long lines

This is a deliberately long paragraph line used to check horizontal scrolling
and wrap: lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do
eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim
veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea
commodo consequat. **bold tail** and `code tail`.

```text
this is a deliberately long fenced line: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
```

## 9. Unicode and tabs

Привет, мир! Ελληνικά, 日本語, emoji 🎉, combining e\u0301, tabs	between	words.

## 10. Unclosed fence at end of file

```python
def unclosed():
    return 1
