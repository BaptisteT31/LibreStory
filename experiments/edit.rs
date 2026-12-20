// SPDX-License-Identifier: GPL-3.0-only
// Same trusted-buffer contract as edit.cpp. No allocator crosses the ABI.
#[repr(C)]
pub struct Clip {
    start: i64,
    length: i64,
    source: i64,
}
#[repr(C)]
pub struct Edit {
    pair: i64,
    roll: i64,
    slip: i64,
}

/// # Safety
/// Caller provides aligned, valid, nonoverlapping arrays of the stated lengths.
/// Linked clips start identical and coordinates are within the fixture bounds.
#[no_mangle]
pub unsafe extern "C" fn replay(
    data: *mut Clip,
    count: usize,
    edits: *const Edit,
    n: usize,
) -> i64 {
    let clips = std::slice::from_raw_parts_mut(data, count);
    let mut rejected = 0;
    for &Edit { pair, roll, slip } in std::slice::from_raw_parts(edits, n) {
        if pair < 0
            || count < 14
            || pair as usize > (count - 14) / 2
            || !(-8..=8).contains(&roll)
            || !(-8..=8).contains(&slip)
        {
            rejected += 1;
            continue;
        }
        let i = pair as usize * 2;
        let a = &clips[i];
        let b = &clips[i + 12];
        if a.length + roll < 1 || b.length - roll < 1 || a.source + slip < 0 || b.source + roll < 0
        {
            rejected += 1;
            continue;
        }
        for j in i..=i + 1 {
            clips[j].length += roll;
            clips[j].source += slip;
            clips[j + 12].start += roll;
            clips[j + 12].source += roll;
            clips[j + 12].length -= roll;
        }
    }
    rejected
}
