// Ghidra headless post-script for the 1998 Speed Busters binaries.
//
// The Watcom linkers left the PE export/import data directories unusable, so
// Ghidra imports the module with FUN_xxxx names only. This script is handed the
// export table (computed by tools/peinfo.py), names and types the functions as
// stdcall, and decompiles them to one .c file each, so docs/render_dll_spec.md
// can cite "rendergl3.dll _DisplayTriangles@8 at 0x403264".
//
//   analyzeHeadless <projdir> <projname> -import <file> \
//       -postScript SbDecompile.java <outDir> <filterFile|regex> [exportsFile]
//
// exportsFile lines:  name<TAB>rva
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompiledFunction;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionManager;
import ghidra.program.model.symbol.SourceType;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.PrintWriter;
import java.util.ArrayList;
import java.util.List;
import java.util.regex.Pattern;

public class SbDecompile extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String outDir = args.length > 0 ? args[0] : "decomp";
        String filter = readFilter(args.length > 1 ? args[1] : null);
        List<String[]> exportList = readExports(args.length > 2 ? args[2] : null);

        new File(outDir).mkdirs();
        DecompInterface dec = new DecompInterface();
        dec.openProgram(currentProgram);
        Pattern p = Pattern.compile(filter);
        FunctionManager fm = currentProgram.getFunctionManager();
        Address base = currentProgram.getImageBase();
        String mod = currentProgram.getName().replaceAll("[^A-Za-z0-9_.-]", "_");

        List<Function> todo = new ArrayList<Function>();
        int created = 0;
        for (String[] ex : exportList) {
            Address a = base.add(Integer.decode("0x" + ex[1]));
            String name = ex[0].replaceAll("[^A-Za-z0-9_]", "_");
            Function f = fm.getFunctionAt(a);
            if (f == null) {
                f = createFunction(a, name);
                created++;
            } else if (!f.getName().equals(name)) {
                /* two exports at one address (SpeedBusters.exe's SND_ aliases): the
                   first name stays */
                try { f.setName(name, SourceType.USER_DEFINED); }
                catch (ghidra.util.exception.DuplicateNameException e) { }
            }
            if (f == null) continue;
            /* the exe's exports are not all stdcall (C++ and cdecl ones too): only
               the plug-ins' "_Name@N" are */
            if (ex[0].matches("_.*@[0-9]+")) f.setCallingConvention("stdcall");
            todo.add(f);
        }

        try (PrintWriter index = new PrintWriter(new File(outDir, mod + "_index.txt"));
             PrintWriter all = new PrintWriter(new File(outDir, mod + "_functions.txt"))) {
            int n = 0, fail = 0, total = 0;
            for (Function f : fm.getFunctions(true)) {
                if (monitor.isCancelled()) break;
                all.println(f.getEntryPoint() + "\t" + f.getName() + (f.isThunk() ? "\tthunk" : ""));
                total++;
                if (!todo.contains(f) && !p.matcher(f.getName()).find()) continue;
                DecompiledFunction df = dec.decompileFunction(f, 120, monitor).getDecompiledFunction();
                String safe = f.getName().replaceAll("[^A-Za-z0-9_.-]", "_");
                try (PrintWriter w = new PrintWriter(new File(outDir, mod + "__" + safe + ".c"))) {
                    if (df != null) {
                        w.println("/* " + mod + "  " + f.getEntryPoint() + "  " + f.getName()
                                  + "  args=" + f.getParameterCount() + " */");
                        w.println(df.getC());
                        index.println(mod + "__" + safe + ".c\t" + f.getEntryPoint() + "\t" + f.getName());
                        n++;
                    } else {
                        w.println("/* " + mod + "  " + f.getEntryPoint() + "  " + f.getName()
                                  + " : DECOMPILE FAILED */");
                        index.println(mod + "__" + safe + ".c\t" + f.getEntryPoint() + "\t"
                                      + f.getName() + "\tFAILED");
                        fail++;
                    }
                }
            }
            println("SbDecompile: " + total + " functions known, " + created
                    + " exports created, " + n + " decompiled, " + fail + " failed -> " + outDir);
        }
    }

    /** args[1] is a regex, or a path to a file with one regex per line (a file
        keeps the | of a regex away from cmd.exe, which eats it through the .bat). */
    private String readFilter(String arg) throws Exception {
        if (arg == null) return ".*";
        if (!new File(arg).isFile()) return arg;
        StringBuilder sb = new StringBuilder();
        try (BufferedReader br = new BufferedReader(new FileReader(arg))) {
            String line;
            while ((line = br.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty() || line.startsWith("#")) continue;
                sb.append(sb.length() > 0 ? "|" : "").append("(").append(line).append(")");
            }
        }
        return sb.length() > 0 ? sb.toString() : ".*";
    }

    private List<String[]> readExports(String path) throws Exception {
        List<String[]> out = new ArrayList<String[]>();
        if (path == null || !new File(path).isFile()) return out;
        try (BufferedReader br = new BufferedReader(new FileReader(path))) {
            String line;
            while ((line = br.readLine()) != null) {
                String[] parts = line.split("\\s+");
                if (parts.length < 2 || parts[0].startsWith("#")) continue;
                out.add(new String[] { parts[0], parts[1].replace("0x", "") });
            }
        }
        return out;
    }
}
