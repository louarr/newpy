# NewPy Team Onboarding Guide

Get from zero to compiling native Windows `.exe` tools in under 2 minutes — no Visual Studio or LLVM install required when using the portable bundle.

## 1. Install (30 seconds)
1. Unzip `newpy-<version>-win64-portable.zip` anywhere temporary.
2. Double-click **`install.cmd`** (or run `.\install.cmd` in a terminal).
   - Installs to `%LOCALAPPDATA%\NewPy\bin` (no admin rights required).
   - Adds `newpyc` and `mini_ide` to your User `PATH`.
   - Installs the bundled VS Code extension automatically if `code` is on `PATH`.
3. Open a new terminal and verify:
   ```powershell
   newpyc --version
   newpyc doctor
   ```

## 2. Everyday Commands
```powershell
# Run a single file immediately
newpyc run hello.np

# Compile a standalone .exe (fast default -O2)
newpyc hello.np -o hello.exe

# Smallest standalone .exe (size-optimized + stripped)
newpyc hello.np -Oz --no-trace -o hello.exe

# Native GUI app with no console window
newpyc app.np --windows -O2 -o app.exe

# Scaffold a new project
newpyc new mytool --cli
cd mytool
newpyc run
newpyc test
```

## 3. Editors & Debugging
- **VS Code:** Open any `.np` file for live diagnostics, completions across all 34 `std` modules, Go to Definition (`F12`), Rename (`F2`), and native **F5 Debugging** (breakpoints, watch/locals, step in/over).
- **Mini-IDE:** Launch `mini_ide` from your terminal or `%LOCALAPPDATA%\NewPy\bin\mini_ide.exe`.

## 4. Quick Recipes

### Query Windows (WMI) & Write Excel (`std/com`)
```python
import com

for row in com.wmi_rows("SELECT Caption, Version FROM Win32_OperatingSystem", ["Caption", "Version"])
    print(row["Caption"], row["Version"])
end

with com.create("Excel.Application") as xl
    xl.set_bool("Visible", False)
    with xl.get_obj("Workbooks") as books
        with books.call_obj("Add") as wb
            with wb.get_obj("ActiveSheet") as ws
                with ws.get_obj("Range", [com.s("A1:B2")]) as rng
                    rng.set_grid([["Item", "Qty"], ["Widget", "42"]])
                    print(rng.get_grid())
                end
            end
            wb.call("Close", [com.b(False)])
        end
    end
    xl.call("Quit")
end
```

### Numeric Arrays & Linear Algebra (`std/ndarray`)
```python
import ndarray as np

A = np.from_2d([[3.0, 1.0], [1.0, 2.0]])
b = np.from_list([9.0, 8.0])
print("x =", np.solve(A, b))
```

## 5. Upgrading & Uninstalling
- **Upgrade:** Unzip the newer portable bundle and double-click `install.cmd` — it cleanly replaces `%LOCALAPPDATA%\NewPy\bin` and updates the VS Code extension.
- **Uninstall:** Run `pwsh -File %LOCALAPPDATA%\NewPy\uninstall.ps1`.
- **Inspect stdlib:** Run `newpyc doc` (all 34 modules) or `newpyc doc <module>`.

## 4. Automated Releases (Maintainers)
Tagging a release (`git tag v0.47.0 && git push origin v0.47.0`) or triggering **Actions → NewPy Release → Run workflow** builds and attaches:
- `newpy-<ver>-win64-portable.zip` (with `mini_ide.exe`, bundled VS Code `.vsix`, and clean-PATH smoke test)
- `newpy-<ver>-linux-x86_64.tar.gz`
- `newpy-lang-<ver>.vsix`
- `SHA256SUMS.txt`
