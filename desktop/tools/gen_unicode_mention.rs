// 022 D13：@提及的 Unicode 判定表生成器（只用 std，不进构建依赖）。
// 服务端 api/src/services/push.rs 用 Rust 的 char::is_alphanumeric 判断 @ 之后的记号字符，用 str::to_lowercase 做大小写规整，
// 客户端必须与它完全一致，所以由 Rust 自己遍历全部码点输出表。
//
// 生成：  RUSTC_VERSION="$(rustc --version)" 前缀后运行：rustc -O desktop/tools/gen_unicode_mention.rs -o .claude/scratch/gen_um && .claude/scratch/gen_um > desktop/src/unicode_mention_data.c
// 校验：  rustc ... && .claude/scratch/gen_um | diff - desktop/src/unicode_mention_data.c
// 表随 Rust 的 Unicode 版本变化；生成文件头部写明 rustc 版本不可得时的 Unicode 版本（char::UNICODE_VERSION 不稳定，故只写 rustc 命令）。
use std::fmt::Write;

fn ranges<F: Fn(char) -> bool>(f: F) -> Vec<(u32, u32)> {
    let mut out: Vec<(u32, u32)> = Vec::new();
    for cp in 0..=0x10FFFFu32 {
        if let Some(c) = char::from_u32(cp) {
            if f(c) {
                match out.last_mut() {
                    Some(last) if last.1 + 1 == cp => last.1 = cp,
                    _ => out.push((cp, cp)),
                }
            }
        }
    }
    out
}

fn emit_ranges(s: &mut String, name: &str, r: &[(u32, u32)]) {
    writeln!(s, "const uint32_t {}[][2] = {{", name).unwrap();
    for (i, (a, b)) in r.iter().enumerate() {
        if i % 6 == 0 {
            s.push_str("    ");
        }
        write!(s, "{{0x{:X}, 0x{:X}}},", a, b).unwrap();
        s.push(if i % 6 == 5 || i + 1 == r.len() { '\n' } else { ' ' });
    }
    writeln!(s, "}};\nconst int {}_N = {};\n", name, r.len()).unwrap();
}

fn main() {
    let mut s = String::new();
    s.push_str("/* 由 desktop/tools/gen_unicode_mention.rs 生成，勿手改。生成方式见该文件头部。\n");
    s.push_str(" * alnum：Rust char::is_alphanumeric；space：char::is_whitespace；cased：is_lowercase || is_uppercase；\n");
    s.push_str(" * lower1：to_lowercase 为单个不同码点的映射；lower_multi：映射成多个码点（含 İ → i + U+0307）。\n");
    writeln!(s, " * 生成所用 Rust：{}（由环境变量 RUSTC_VERSION 传入，值取 `rustc --version`）。 */", std::env::var("RUSTC_VERSION").unwrap_or_else(|_| "未记录".into())).unwrap();
    s.push_str("#include \"unicode_mention.h\"\n\n");
    emit_ranges(&mut s, "um_alnum", &ranges(|c| c.is_alphanumeric()));
    emit_ranges(&mut s, "um_space", &ranges(|c| c.is_whitespace()));
    emit_ranges(&mut s, "um_cased", &ranges(|c| c.is_lowercase() || c.is_uppercase()));
    let mut l1: Vec<(u32, u32)> = Vec::new();
    let mut lm: Vec<(u32, Vec<u32>)> = Vec::new();
    for cp in 0..=0x10FFFFu32 {
        if let Some(c) = char::from_u32(cp) {
            let l: Vec<u32> = c.to_lowercase().map(|x| x as u32).collect();
            if l.len() == 1 {
                if l[0] != cp {
                    l1.push((cp, l[0]));
                }
            } else {
                lm.push((cp, l));
            }
        }
    }
    s.push_str("const uint32_t um_lower1[][2] = {\n");
    for (i, (a, b)) in l1.iter().enumerate() {
        if i % 6 == 0 {
            s.push_str("    ");
        }
        write!(s, "{{0x{:X}, 0x{:X}}},", a, b).unwrap();
        s.push(if i % 6 == 5 || i + 1 == l1.len() { '\n' } else { ' ' });
    }
    writeln!(s, "}};\nconst int um_lower1_N = {};\n", l1.len()).unwrap();
    s.push_str("const um_multi um_lower_multi[] = {\n");
    for (cp, l) in &lm {
        let mut v = l.clone();
        while v.len() < 3 {
            v.push(0);
        }
        writeln!(s, "    {{0x{:X}, {}, {{0x{:X}, 0x{:X}, 0x{:X}}}}},", cp, l.len(), v[0], v[1], v[2]).unwrap();
    }
    writeln!(s, "}};\nconst int um_lower_multi_N = {};", lm.len()).unwrap();
    print!("{}", s);
}
