/**
 * Netlify's Next.js plugin copies .next/standalone with fs.cp, which tries
 * to recreate Windows junctions/symlinks as real symlinks — that fails with
 * EPERM for unprivileged users. Replace every link under .next/standalone
 * with a real copy of its target so the copy step sees plain directories.
 *
 * Runs as part of the netlify.toml build command, after `next build`.
 */
import {
  existsSync,
  readdirSync,
  lstatSync,
  readlinkSync,
  realpathSync,
  rmdirSync,
  statSync,
  cpSync,
} from "node:fs";
import { join } from "node:path";

const root = join(process.cwd(), ".next", "standalone");
if (process.platform !== "win32") {
  // fs.cp recreates symlinks fine on POSIX; this workaround is Windows-only.
  console.log("[fix-standalone-links] not Windows, skipping");
  process.exit(0);
}
if (!existsSync(root)) {
  console.log("[fix-standalone-links] .next/standalone not found, skipping");
  process.exit(0);
}

let fixed = 0;

function walk(dir) {
  let entries;
  try {
    entries = readdirSync(dir);
  } catch {
    return;
  }
  for (const name of entries) {
    const p = join(dir, name);
    let st;
    try {
      st = lstatSync(p);
    } catch {
      continue;
    }
    if (st.isSymbolicLink()) {
      let target;
      try {
        target = realpathSync(p); // resolve before removing the link
      } catch {
        console.warn(`[fix-standalone-links] broken link, removing: ${p}`);
        try {
          rmdirSync(p);
        } catch {
          /* ignore */
        }
        continue;
      }
      // rmdir on a junction/symlink removes only the link, not the target
      rmdirSync(p);
      if (statSync(target).isDirectory()) {
        cpSync(target, p, { recursive: true });
      } else {
        cpSync(target, p);
      }
      fixed += 1;
      console.log(`[fix-standalone-links] dereferenced: ${p}`);
    } else if (st.isDirectory()) {
      walk(p);
    }
  }
}

walk(root);
console.log(`[fix-standalone-links] replaced ${fixed} link(s) with copies`);
