// 生成 char::is_alphanumeric 的非 ASCII 区段表（C 数组），供 msg_extras.c 使用。
fn main() {
    let mut ranges: Vec<(u32, u32)> = Vec::new();
    let mut start: Option<u32> = None;
    let mut prev = 0u32;
    for cp in 0x80u32..=0x10FFFF {
        let ok = char::from_u32(cp).map(|c| c.is_alphanumeric()).unwrap_or(false);
        match (ok, start) {
            (true, None) => start = Some(cp),
            (false, Some(s)) => {
                ranges.push((s, prev));
                start = None;
            }
            _ => {}
        }
        prev = cp;
    }
    if let Some(s) = start {
        ranges.push((s, 0x10FFFF));
    }
    println!("/* {} ranges, Unicode {:?} */", ranges.len(), char::UNICODE_VERSION);
    let mut line = String::new();
    for (a, b) in &ranges {
        let item = format!("{{0x{:X},0x{:X}}},", a, b);
        if line.len() + item.len() > 110 {
            println!("    {}", line.trim_end());
            line.clear();
        }
        line.push_str(&item);
    }
    if !line.is_empty() {
        println!("    {}", line.trim_end());
    }
}
