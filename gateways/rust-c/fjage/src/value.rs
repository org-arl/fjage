use crate::AgentID;
use crate::base64;
use serde_json::Value as Json;
use std::collections::BTreeMap;

/// A complex number.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Complex<T> {
    pub re: T,
    pub im: T,
}

impl<T> Complex<T> {
    pub fn new(re: T, im: T) -> Complex<T> {
        Complex { re, im }
    }
}

/// Real and imaginary parts in turn, as a complex array travels.
pub(crate) fn interleaved<T: Copy>(values: &[Complex<T>]) -> Vec<T> {
    values.iter().flat_map(|z| [z.re, z.im]).collect()
}

/// The complex numbers that an array of real and imaginary parts in turn holds.
pub(crate) fn paired<T: Copy>(parts: &[T]) -> Vec<Complex<T>> {
    if parts.len() % 2 != 0 {
        log::warn!("a complex array has an odd number of parts, dropping the last");
    }
    parts
        .chunks_exact(2)
        .map(|pair| Complex::new(pair[0], pair[1]))
        .collect()
}

/// An array of `f32` that holds either real or complex numbers.
#[derive(Clone, Debug, PartialEq)]
pub enum FloatArray {
    Real(Vec<f32>),
    Complex(Vec<Complex<f32>>),
}

/// An array of `f64` that holds either real or complex numbers.
#[derive(Clone, Debug, PartialEq)]
pub enum DoubleArray {
    Real(Vec<f64>),
    Complex(Vec<Complex<f64>>),
}

impl Default for FloatArray {
    fn default() -> Self {
        FloatArray::Real(Vec::new())
    }
}

impl Default for DoubleArray {
    fn default() -> Self {
        DoubleArray::Real(Vec::new())
    }
}

/// A value of any type that a message field or an agent parameter can hold.
///
/// Numeric arrays have their own cases, so that large arrays stay compact and
/// keep their element type when a message is sent on.
#[derive(Clone, Debug, Default, PartialEq)]
pub enum Value {
    #[default]
    Null,
    Bool(bool),
    Int(i64),
    Float(f64),
    String(String),
    Bytes(Vec<u8>),
    Shorts(Vec<i16>),
    Ints(Vec<i32>),
    Longs(Vec<i64>),
    Floats(Vec<f32>),
    Doubles(Vec<f64>),
    ComplexFloats(Vec<Complex<f32>>),
    ComplexDoubles(Vec<Complex<f64>>),
    List(Vec<Value>),
    Map(BTreeMap<String, Value>),
}

/// Conversion from a [`Value`] to a Rust type, used for message fields and
/// agent parameters. Returns `None` if the value is of another type.
pub trait FromValue: Sized {
    fn from_value(value: &Value) -> Option<Self>;

    /// The value of a field of `msg`. An agent ID is tied to the gateway that the message came through.
    #[doc(hidden)]
    fn from_field(value: &Value, _msg: &crate::GenericMessage) -> Option<Self> {
        Self::from_value(value)
    }

    /// The state that means a field has no value, for a type that has one.
    #[doc(hidden)]
    fn unset() -> Option<Self> {
        None
    }
}

macro_rules! array_codec {
    ($pack:ident, $unpack:ident, $t:ty) => {
        fn $pack(values: &[$t]) -> String {
            let mut bytes = Vec::with_capacity(std::mem::size_of_val(values));
            for v in values {
                bytes.extend_from_slice(&v.to_le_bytes());
            }
            base64::encode(&bytes)
        }

        fn $unpack(text: &str) -> Option<Vec<$t>> {
            const SIZE: usize = std::mem::size_of::<$t>();
            let bytes = base64::decode(text)?;
            if bytes.len() % SIZE != 0 {
                return None;
            }
            Some(
                bytes
                    .chunks_exact(SIZE)
                    .map(|c| <$t>::from_le_bytes(c.try_into().unwrap()))
                    .collect(),
            )
        }
    };
}

array_codec!(pack_shorts, unpack_shorts, i16);
array_codec!(pack_ints, unpack_ints, i32);
array_codec!(pack_longs, unpack_longs, i64);
array_codec!(pack_floats, unpack_floats, f32);
array_codec!(pack_doubles, unpack_doubles, f64);

fn packed(clazz: &str, data: String) -> Json {
    let mut object = serde_json::Map::new();
    object.insert("clazz".into(), Json::String(clazz.into()));
    object.insert("data".into(), Json::String(data));
    Json::Object(object)
}

fn unpack(clazz: &str, data: &str) -> Option<Value> {
    Some(match clazz {
        "[B" => Value::Bytes(base64::decode(data)?),
        "[S" => Value::Shorts(unpack_shorts(data)?),
        "[I" => Value::Ints(unpack_ints(data)?),
        "[J" => Value::Longs(unpack_longs(data)?),
        "[F" => Value::Floats(unpack_floats(data)?),
        "[D" => Value::Doubles(unpack_doubles(data)?),
        _ => return None,
    })
}

// Stands for an infinite number while a line is read, as JSON has no way to
// write one. Java writes it as a bare `Infinity`, which is not JSON.
const INFINITE_MARK: char = '\u{f8ff}';
const INFINITE: &str = "\u{f8ff}fjage:Infinity";
const NEGATIVE_INFINITE: &str = "\u{f8ff}fjage:-Infinity";

/// Reads a line from the master container, which may hold the bare words
/// `NaN`, `Infinity` and `-Infinity` where a number is expected.
pub(crate) fn parse_line(text: &str) -> Option<Json> {
    serde_json::from_str(text)
        .or_else(|_| serde_json::from_str(&without_bare_words(text)))
        .ok()
}

fn without_bare_words(text: &str) -> String {
    let mut result = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(start) = rest.find('"') {
        let (bare, quoted) = rest.split_at(start);
        push_without_bare_words(&mut result, bare);
        let end = string_end(quoted);
        result.push_str(&quoted[..end]);
        rest = &quoted[end..];
    }
    push_without_bare_words(&mut result, rest);
    result
}

/// The length of the JSON string that `text` starts with, quotes included.
fn string_end(text: &str) -> usize {
    let bytes = text.as_bytes();
    let mut end = 1;
    while let Some(offset) = bytes
        .get(end..)
        .and_then(|rest| rest.iter().position(|&b| b == b'"' || b == b'\\'))
    {
        if bytes[end + offset] == b'"' {
            return end + offset + 1;
        }
        end += offset + 2;
    }
    text.len()
}

fn push_without_bare_words(result: &mut String, bare: &str) {
    let mut rest = bare;
    while let Some(start) = rest.bytes().position(|b| b == b'N' || b == b'I') {
        let (before, word) = rest.split_at(start);
        if let Some(after) = word.strip_prefix("NaN") {
            result.push_str(before);
            result.push_str("null");
            rest = after;
        } else if let Some(after) = word.strip_prefix("Infinity") {
            let (before, marker) = match before.strip_suffix('-') {
                Some(before) => (before, NEGATIVE_INFINITE),
                None => (before, INFINITE),
            };
            result.push_str(before);
            result.push('"');
            result.push_str(marker);
            result.push('"');
            rest = after;
        } else {
            result.push_str(before);
            result.push_str(&word[..1]);
            rest = &word[1..];
        }
    }
    result.push_str(rest);
}

/// Writes the infinite numbers in a line as Java does, as the bare words
/// `Infinity` and `-Infinity`.
pub(crate) fn with_bare_infinity(text: String) -> String {
    if !text.contains(INFINITE_MARK) {
        return text;
    }
    text.replace(&format!("\"{NEGATIVE_INFINITE}\""), "-Infinity")
        .replace(&format!("\"{INFINITE}\""), "Infinity")
}

fn float_json(v: f64) -> Json {
    match serde_json::Number::from_f64(v) {
        Some(number) => Json::Number(number),
        None if v == f64::INFINITY => Json::String(INFINITE.into()),
        None if v == f64::NEG_INFINITY => Json::String(NEGATIVE_INFINITE.into()),
        None => Json::Null,
    }
}

impl Value {
    pub(crate) fn from_json(json: Json) -> Value {
        match json {
            Json::Null => Value::Null,
            Json::Bool(b) => Value::Bool(b),
            Json::Number(n) => match n.as_i64() {
                Some(i) => Value::Int(i),
                None => Value::Float(n.as_f64().unwrap_or(f64::NAN)),
            },
            Json::String(s) if s == INFINITE => Value::Float(f64::INFINITY),
            Json::String(s) if s == NEGATIVE_INFINITE => Value::Float(f64::NEG_INFINITY),
            Json::String(s) => Value::String(s),
            Json::Array(items) => Value::List(items.into_iter().map(Value::from_json).collect()),
            Json::Object(object) => {
                if object.len() == 2 {
                    if let (Some(Json::String(clazz)), Some(Json::String(data))) =
                        (object.get("clazz"), object.get("data"))
                    {
                        if let Some(array) = unpack(clazz, data) {
                            return array;
                        }
                    }
                }
                Value::Map(
                    object
                        .into_iter()
                        .map(|(k, v)| (k, Value::from_json(v)))
                        .collect(),
                )
            }
        }
    }

    pub(crate) fn to_json(&self) -> Json {
        match self {
            Value::Null => Json::Null,
            Value::Bool(b) => Json::Bool(*b),
            Value::Int(i) => Json::Number((*i).into()),
            Value::Float(f) => float_json(*f),
            Value::String(s) => Json::String(s.clone()),
            Value::Bytes(v) => packed("[B", base64::encode(v)),
            Value::Shorts(v) => packed("[S", pack_shorts(v)),
            Value::Ints(v) => packed("[I", pack_ints(v)),
            Value::Longs(v) => packed("[J", pack_longs(v)),
            Value::Floats(v) => packed("[F", pack_floats(v)),
            Value::Doubles(v) => packed("[D", pack_doubles(v)),
            Value::ComplexFloats(v) => packed("[F", pack_floats(&interleaved(v))),
            Value::ComplexDoubles(v) => packed("[D", pack_doubles(&interleaved(v))),
            Value::List(items) => Json::Array(items.iter().map(Value::to_json).collect()),
            Value::Map(map) => {
                Json::Object(map.iter().map(|(k, v)| (k.clone(), v.to_json())).collect())
            }
        }
    }

    /// The value itself, or what it holds if it is a value that Java sends
    /// with the name of its class, as it does an enum constant:
    /// `{"clazz": "org.example.Mode", "data": "FAST"}`.
    pub(crate) fn data(&self) -> &Value {
        match self {
            Value::Map(map)
                if map.len() == 2 && matches!(map.get("clazz"), Some(Value::String(_))) =>
            {
                map.get("data").unwrap_or(self)
            }
            _ => self,
        }
    }

    /// True for a value that is left out of a message when sending.
    pub(crate) fn is_absent(&self) -> bool {
        match self {
            Value::Null => true,
            Value::Float(f) => f.is_nan(),
            _ => false,
        }
    }

    /// True for an array of complex numbers, which a message marks with a field of its own.
    pub(crate) fn is_complex(&self) -> bool {
        matches!(self, Value::ComplexFloats(_) | Value::ComplexDoubles(_))
    }

    /// Whether a complex array lies somewhere inside this map or list.
    pub(crate) fn holds_complex(&self) -> bool {
        match self {
            Value::List(items) => items.iter().any(|v| v.is_complex() || v.holds_complex()),
            Value::Map(entries) => entries
                .values()
                .any(|v| v.is_complex() || v.holds_complex()),
            _ => false,
        }
    }

    /// This array of real and imaginary parts in turn as an array of complex numbers.
    pub(crate) fn into_complex(self) -> Result<Value, Value> {
        match &self {
            Value::Floats(parts) => Ok(Value::ComplexFloats(paired(parts))),
            Value::Doubles(parts) => Ok(Value::ComplexDoubles(paired(parts))),
            Value::List(_) => match self.numbers() {
                Some(parts) => Ok(Value::ComplexDoubles(paired(&parts))),
                None => Err(self),
            },
            _ => Err(self),
        }
    }

    fn numbers(&self) -> Option<Vec<f64>> {
        Some(match self {
            Value::Bytes(v) => v.iter().map(|&x| f64::from(x as i8)).collect(),
            Value::Shorts(v) => v.iter().map(|&x| f64::from(x)).collect(),
            Value::Ints(v) => v.iter().map(|&x| f64::from(x)).collect(),
            Value::Longs(v) => v.iter().map(|&x| x as f64).collect(),
            Value::Floats(v) => v.iter().map(|&x| f64::from(x)).collect(),
            Value::Doubles(v) => v.clone(),
            Value::List(items) => items
                .iter()
                .map(|item| match item {
                    Value::Null => Some(f64::NAN),
                    _ => f64::from_value(item),
                })
                .collect::<Option<_>>()?,
            _ => return None,
        })
    }

    fn integers(&self) -> Option<Vec<i64>> {
        Some(match self {
            Value::Bytes(v) => v.iter().map(|&x| i64::from(x as i8)).collect(),
            Value::Shorts(v) => v.iter().map(|&x| i64::from(x)).collect(),
            Value::Ints(v) => v.iter().map(|&x| i64::from(x)).collect(),
            Value::Longs(v) => v.clone(),
            Value::List(items) => items.iter().map(i64::from_value).collect::<Option<_>>()?,
            _ => return None,
        })
    }
}

macro_rules! value_from {
    ($t:ty, $v:ident => $e:expr) => {
        impl From<$t> for Value {
            fn from($v: $t) -> Value {
                $e
            }
        }
    };
}

value_from!(bool, v => Value::Bool(v));
value_from!(i32, v => Value::Int(i64::from(v)));
value_from!(i64, v => Value::Int(v));
value_from!(f32, v => Value::Float(f64::from(v)));
value_from!(f64, v => Value::Float(v));
value_from!(&str, v => Value::String(v.to_string()));
value_from!(String, v => Value::String(v));
value_from!(&AgentID, v => Value::String(v.to_json()));
value_from!(AgentID, v => Value::String(v.to_json()));
value_from!(Vec<u8>, v => Value::Bytes(v));
value_from!(Vec<i16>, v => Value::Shorts(v));
value_from!(Vec<i32>, v => Value::Ints(v));
value_from!(Vec<i64>, v => Value::Longs(v));
value_from!(Vec<f32>, v => Value::Floats(v));
value_from!(Vec<f64>, v => Value::Doubles(v));
value_from!(Vec<Complex<f32>>, v => Value::ComplexFloats(v));
value_from!(Vec<Complex<f64>>, v => Value::ComplexDoubles(v));
value_from!(FloatArray, v => match v {
    FloatArray::Real(values) => Value::Floats(values),
    FloatArray::Complex(values) => Value::ComplexFloats(values),
});
value_from!(DoubleArray, v => match v {
    DoubleArray::Real(values) => Value::Doubles(values),
    DoubleArray::Complex(values) => Value::ComplexDoubles(values),
});
value_from!(Vec<String>, v => Value::List(v.into_iter().map(Value::String).collect()));
value_from!(Vec<Value>, v => Value::List(v));
value_from!(BTreeMap<String, Value>, v => Value::Map(v));

impl<T: Into<Value>> From<Option<T>> for Value {
    fn from(v: Option<T>) -> Value {
        v.map_or(Value::Null, Into::into)
    }
}

/// A field that `#[list]` can tag: an array of numbers that is always sent as
/// a plain JSON array.
#[doc(hidden)]
#[diagnostic::on_unimplemented(
    message = "`#[list]` is for a field of type `Vec<i32>`, `Vec<i64>`, `Vec<f32>` or `Vec<f64>`, or an `Option` of one",
    label = "this field cannot be tagged as a list"
)]
pub trait ListField {
    fn to_list(&self) -> Value;
}

macro_rules! list_field {
    ($t:ty) => {
        impl ListField for Vec<$t> {
            fn to_list(&self) -> Value {
                Value::List(self.iter().map(|&x| Value::from(x)).collect())
            }
        }
    };
}

list_field!(i32);
list_field!(i64);
list_field!(f32);
list_field!(f64);

impl<T: ListField> ListField for Option<T> {
    fn to_list(&self) -> Value {
        self.as_ref().map_or(Value::Null, ListField::to_list)
    }
}

impl FromValue for Value {
    fn from_value(value: &Value) -> Option<Self> {
        Some(value.clone())
    }
}

impl FromValue for bool {
    fn from_value(value: &Value) -> Option<Self> {
        match value.data() {
            Value::Bool(b) => Some(*b),
            _ => None,
        }
    }
}

impl FromValue for i64 {
    fn from_value(value: &Value) -> Option<Self> {
        match value.data() {
            Value::Int(i) => Some(*i),
            Value::Float(f) if f.fract() == 0.0 && f.abs() < 9.0e15 => Some(*f as i64),
            _ => None,
        }
    }
}

impl FromValue for i32 {
    fn from_value(value: &Value) -> Option<Self> {
        i64::from_value(value).and_then(|i| i32::try_from(i).ok())
    }
}

impl FromValue for f64 {
    fn from_value(value: &Value) -> Option<Self> {
        match value.data() {
            Value::Int(i) => Some(*i as f64),
            Value::Float(f) => Some(*f),
            _ => None,
        }
    }

    fn unset() -> Option<Self> {
        Some(f64::NAN)
    }
}

impl FromValue for f32 {
    fn from_value(value: &Value) -> Option<Self> {
        f64::from_value(value).map(|f| f as f32)
    }

    fn unset() -> Option<Self> {
        Some(f32::NAN)
    }
}

impl FromValue for String {
    fn from_value(value: &Value) -> Option<Self> {
        match value.data() {
            Value::String(s) => Some(s.clone()),
            _ => None,
        }
    }
}

impl FromValue for AgentID {
    fn from_value(value: &Value) -> Option<Self> {
        match value.data() {
            Value::String(s) => Some(AgentID::from_json(s)),
            _ => None,
        }
    }

    fn from_field(value: &Value, msg: &crate::GenericMessage) -> Option<Self> {
        crate::aid::agent_in(msg, value)
    }
}

impl FromValue for Vec<u8> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Bytes(v) => Some(v.clone()),
            _ => value
                .integers()?
                .into_iter()
                .map(|i| {
                    if (-128..=255).contains(&i) {
                        Some(i as u8)
                    } else {
                        None
                    }
                })
                .collect(),
        }
    }
}

macro_rules! integer_array_from_value {
    ($t:ty, $case:ident) => {
        impl FromValue for Vec<$t> {
            fn from_value(value: &Value) -> Option<Self> {
                match value {
                    Value::$case(v) => Some(v.clone()),
                    _ => value
                        .integers()?
                        .into_iter()
                        .map(|i| <$t>::try_from(i).ok())
                        .collect(),
                }
            }
        }
    };
}

integer_array_from_value!(i16, Shorts);
integer_array_from_value!(i32, Ints);
integer_array_from_value!(i64, Longs);

impl FromValue for Vec<f32> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Floats(v) => Some(v.clone()),
            _ => Some(value.numbers()?.into_iter().map(|f| f as f32).collect()),
        }
    }
}

impl FromValue for Vec<f64> {
    fn from_value(value: &Value) -> Option<Self> {
        value.numbers()
    }
}

impl FromValue for FloatArray {
    fn from_value(value: &Value) -> Option<Self> {
        Some(match value {
            Value::ComplexFloats(v) => FloatArray::Complex(v.clone()),
            Value::ComplexDoubles(v) => FloatArray::Complex(
                v.iter()
                    .map(|z| Complex::new(z.re as f32, z.im as f32))
                    .collect(),
            ),
            _ => FloatArray::Real(Vec::<f32>::from_value(value)?),
        })
    }
}

impl FromValue for DoubleArray {
    fn from_value(value: &Value) -> Option<Self> {
        Some(match value {
            Value::ComplexDoubles(v) => DoubleArray::Complex(v.clone()),
            Value::ComplexFloats(v) => DoubleArray::Complex(
                v.iter()
                    .map(|z| Complex::new(f64::from(z.re), f64::from(z.im)))
                    .collect(),
            ),
            _ => DoubleArray::Real(Vec::<f64>::from_value(value)?),
        })
    }
}

impl FromValue for Vec<String> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::List(items) => items.iter().map(String::from_value).collect(),
            _ => None,
        }
    }
}

impl FromValue for Vec<Value> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::List(items) => Some(items.clone()),
            _ => None,
        }
    }
}

impl FromValue for BTreeMap<String, Value> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Map(map) => Some(map.clone()),
            _ => None,
        }
    }
}

impl<T: FromValue> FromValue for Option<T> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Null => Some(None),
            _ => T::from_value(value).map(Some),
        }
    }

    fn from_field(value: &Value, msg: &crate::GenericMessage) -> Option<Self> {
        match value {
            Value::Null => Some(None),
            _ => T::from_field(value, msg).map(Some),
        }
    }

    fn unset() -> Option<Self> {
        Some(None)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parse(text: &str) -> Value {
        Value::from_json(serde_json::from_str(text).unwrap())
    }

    #[test]
    fn decodes_plain_values() {
        assert_eq!(parse("null"), Value::Null);
        assert_eq!(parse("true"), Value::Bool(true));
        assert_eq!(parse("42"), Value::Int(42));
        assert_eq!(parse("2.5"), Value::Float(2.5));
        assert_eq!(parse("\"hi\""), Value::String("hi".into()));
        assert_eq!(
            parse("[1, 2.5]"),
            Value::List(vec![Value::Int(1), Value::Float(2.5)])
        );
    }

    #[test]
    fn decodes_base64_arrays_from_the_protocol_examples() {
        assert_eq!(
            parse(r#"{"clazz": "[B", "data": "aGVsbG8gd29ybGQh"}"#),
            Value::Bytes(b"hello world!".to_vec())
        );
        assert_eq!(
            parse(r#"{"clazz": "[D", "data": "AAAAAAAA8D8AAAAAAAAAQDMzMzMzMwtA"}"#),
            Value::Doubles(vec![1.0, 2.0, 3.4])
        );
    }

    #[test]
    fn base64_arrays_round_trip() {
        let values = [
            Value::Bytes(vec![0, 1, 254, 255]),
            Value::Shorts(vec![-2, 0, 300]),
            Value::Ints(vec![i32::MIN, -1, 0, i32::MAX]),
            Value::Longs(vec![i64::MIN, 0, i64::MAX]),
            Value::Floats(vec![-1.5, 0.0, 3.25]),
            Value::Doubles(vec![-1.5, 0.0, 1e300]),
        ];
        for v in values {
            assert_eq!(Value::from_json(v.to_json()), v);
        }
    }

    #[test]
    fn keeps_a_class_and_data_pair_and_reads_its_data_as_a_type() {
        let text = r#"{"clazz":"org.example.Priority","data":"HIGH"}"#;
        let v = parse(text);
        assert!(matches!(v, Value::Map(_)));
        assert_eq!(v.to_json().to_string(), text);
        assert_eq!(String::from_value(&v), Some("HIGH".to_string()));
        assert_eq!(
            Option::<String>::from_value(&v),
            Some(Some("HIGH".to_string()))
        );
        assert_eq!(AgentID::from_value(&v), Some(AgentID::new("HIGH")));

        let v = parse(r#"{"clazz": "java.util.Date", "data": 3}"#);
        assert_eq!(i64::from_value(&v), Some(3));
        assert_eq!(String::from_value(&v), None);

        let v = parse(r#"{"clazz": "org.example.Priority", "data": "HIGH", "more": 1}"#);
        assert_eq!(String::from_value(&v), None);
        let bad = parse(r#"{"clazz": "[I", "data": "AAA="}"#);
        assert!(matches!(bad, Value::Map(_)));
    }

    #[test]
    fn writes_infinite_numbers_as_java_does() {
        let v = Value::List(vec![
            f64::INFINITY.into(),
            f64::NEG_INFINITY.into(),
            1.5.into(),
        ]);
        let text = with_bare_infinity(v.to_json().to_string());
        assert_eq!(text, "[Infinity,-Infinity,1.5]");
        assert_eq!(Value::from_json(parse_line(&text).unwrap()), v);
        assert_eq!(with_bare_infinity("[1]".into()), "[1]");
    }

    #[test]
    fn reads_null_in_a_list_as_nan_only_for_floating_point() {
        let list = Value::List(vec![Value::Float(1.5), Value::Null, Value::Int(2)]);
        let doubles = Vec::<f64>::from_value(&list).unwrap();
        assert!(doubles.len() == 3 && doubles[1].is_nan());
        assert_eq!((doubles[0], doubles[2]), (1.5, 2.0));
        let floats = Vec::<f32>::from_value(&list).unwrap();
        assert!(floats.len() == 3 && floats[1].is_nan());

        let whole = Value::List(vec![Value::Int(1), Value::Null]);
        assert_eq!(Vec::<i32>::from_value(&whole), None);
        assert_eq!(Vec::<i64>::from_value(&whole), None);
    }

    #[test]
    fn reads_bare_words_only_outside_strings() {
        let text = r#"{"a": NaN, "b": "NaN \" Infinity", "c": [-Infinity, Infinity], "d": "\\", "e": NaN}"#;
        let json = parse_line(text).unwrap();
        assert_eq!(json["a"], Json::Null);
        assert_eq!(json["b"], "NaN \" Infinity");
        assert_eq!(json["c"][0], NEGATIVE_INFINITE);
        assert_eq!(json["c"][1], INFINITE);
        assert_eq!(json["d"], "\\");
        assert_eq!(json["e"], Json::Null);
        assert!(parse_line(r#"{"a": "unfinished"#).is_none());
    }

    #[test]
    fn nan_becomes_null_in_json() {
        assert_eq!(Value::Float(f64::NAN).to_json(), Json::Null);
        assert!(Value::Float(f64::NAN).is_absent());
        assert!(!Value::Float(0.0).is_absent());
    }

    #[test]
    fn converts_numbers_between_types() {
        assert_eq!(i32::from_value(&Value::Int(7)), Some(7));
        assert_eq!(i32::from_value(&Value::Float(7.0)), Some(7));
        assert_eq!(i32::from_value(&Value::Float(7.5)), None);
        assert_eq!(i32::from_value(&Value::Int(1 << 40)), None);
        assert_eq!(f64::from_value(&Value::Int(7)), Some(7.0));
        assert_eq!(f32::from_value(&Value::String("7".into())), None);
    }

    #[test]
    fn converts_arrays_between_forms() {
        assert_eq!(
            Vec::<f32>::from_value(&parse("[1, 2.5]")),
            Some(vec![1.0, 2.5])
        );
        assert_eq!(
            Vec::<f64>::from_value(&Value::Floats(vec![1.5])),
            Some(vec![1.5])
        );
        assert_eq!(Vec::<i32>::from_value(&parse("[1, 2]")), Some(vec![1, 2]));
        assert_eq!(Vec::<i32>::from_value(&parse("[1, 2.5]")), None);
        assert_eq!(
            Vec::<u8>::from_value(&parse("[-1, 0, 200]")),
            Some(vec![255, 0, 200])
        );
        assert_eq!(
            Vec::<String>::from_value(&parse(r#"["a", "b"]"#)),
            Some(vec!["a".to_string(), "b".to_string()])
        );
    }

    #[test]
    fn optional_values() {
        assert_eq!(Option::<i32>::from_value(&Value::Null), Some(None));
        assert_eq!(Option::<i32>::from_value(&Value::Int(3)), Some(Some(3)));
        assert_eq!(Option::<i32>::from_value(&Value::Bool(true)), None);
        assert_eq!(Value::from(None::<i32>), Value::Null);
    }
}
