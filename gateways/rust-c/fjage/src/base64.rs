const ALPHABET: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

const INVALID: u8 = 0xff;

const SEXTETS: [u8; 256] = {
    let mut table = [INVALID; 256];
    let mut i = 0;
    while i < 64 {
        table[ALPHABET[i] as usize] = i as u8;
        i += 1;
    }
    table
};

fn symbol(n: u32, shift: u32) -> u8 {
    ALPHABET[(n >> shift) as usize & 63]
}

pub(crate) fn encode(bytes: &[u8]) -> String {
    let mut out = Vec::with_capacity(bytes.len().div_ceil(3) * 4);
    let whole = bytes.chunks_exact(3);
    let tail = whole.remainder();
    for b in whole {
        let n = (u32::from(b[0]) << 16) | (u32::from(b[1]) << 8) | u32::from(b[2]);
        out.extend_from_slice(&[symbol(n, 18), symbol(n, 12), symbol(n, 6), symbol(n, 0)]);
    }
    match *tail {
        [a] => {
            let n = u32::from(a) << 16;
            out.extend_from_slice(&[symbol(n, 18), symbol(n, 12), b'=', b'=']);
        }
        [a, b] => {
            let n = (u32::from(a) << 16) | (u32::from(b) << 8);
            out.extend_from_slice(&[symbol(n, 18), symbol(n, 12), symbol(n, 6), b'=']);
        }
        _ => {}
    }
    String::from_utf8(out).unwrap_or_default()
}

/// Whitespace is allowed anywhere, but text without any is decoded without a copy.
pub(crate) fn decode(text: &str) -> Option<Vec<u8>> {
    decode_symbols(text.as_bytes()).or_else(|| {
        if !text.bytes().any(|c| c.is_ascii_whitespace()) {
            return None;
        }
        let symbols: Vec<u8> = text.bytes().filter(|c| !c.is_ascii_whitespace()).collect();
        decode_symbols(&symbols)
    })
}

fn decode_symbols(symbols: &[u8]) -> Option<Vec<u8>> {
    let padding = symbols.iter().rev().take_while(|&&c| c == b'=').count();
    let data = &symbols[..symbols.len() - padding];
    if padding > 2 || data.len() % 4 == 1 {
        return None;
    }
    let mut out = Vec::with_capacity(data.len() / 4 * 3 + 2);
    let whole = data.chunks_exact(4);
    let tail = whole.remainder();
    for chunk in whole {
        let s = [
            SEXTETS[chunk[0] as usize],
            SEXTETS[chunk[1] as usize],
            SEXTETS[chunk[2] as usize],
            SEXTETS[chunk[3] as usize],
        ];
        if (s[0] | s[1] | s[2] | s[3]) == INVALID {
            return None;
        }
        let n = (u32::from(s[0]) << 18)
            | (u32::from(s[1]) << 12)
            | (u32::from(s[2]) << 6)
            | u32::from(s[3]);
        out.extend_from_slice(&[(n >> 16) as u8, (n >> 8) as u8, n as u8]);
    }
    let mut n = 0u32;
    for &c in tail {
        let sextet = SEXTETS[c as usize];
        if sextet == INVALID {
            return None;
        }
        n = (n << 6) | u32::from(sextet);
    }
    match tail.len() {
        2 => out.push((n >> 4) as u8),
        3 => out.extend_from_slice(&[(n >> 10) as u8, (n >> 2) as u8]),
        _ => {}
    }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    // test vectors from RFC 4648 section 10
    const VECTORS: [(&str, &str); 7] = [
        ("", ""),
        ("f", "Zg=="),
        ("fo", "Zm8="),
        ("foo", "Zm9v"),
        ("foob", "Zm9vYg=="),
        ("fooba", "Zm9vYmE="),
        ("foobar", "Zm9vYmFy"),
    ];

    #[test]
    fn encodes_rfc_vectors() {
        for (plain, coded) in VECTORS {
            assert_eq!(encode(plain.as_bytes()), coded);
        }
    }

    #[test]
    fn decodes_rfc_vectors() {
        for (plain, coded) in VECTORS {
            assert_eq!(decode(coded).unwrap(), plain.as_bytes());
        }
    }

    #[test]
    fn decodes_without_padding() {
        assert_eq!(decode("Zm9vYg").unwrap(), b"foob");
    }

    #[test]
    fn decodes_around_whitespace() {
        assert_eq!(decode("Zm9v\nYmFy\r\n").unwrap(), b"foobar");
        assert_eq!(decode(" Zm9v Yg = = ").unwrap(), b"foob");
    }

    #[test]
    fn rejects_bad_input() {
        assert!(decode("Zm9v!A==").is_none());
        assert!(decode("Z").is_none());
        assert!(decode("Zg=a").is_none());
    }

    #[test]
    fn round_trips_all_byte_values() {
        let bytes: Vec<u8> = (0..=255).collect();
        assert_eq!(decode(&encode(&bytes)).unwrap(), bytes);
    }
}
