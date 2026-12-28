use crate::{FromValue, Value};
use std::collections::BTreeMap;
use std::ops::{Deref, DerefMut};

/// All the parameters of an agent, under the names the agent reports. Those
/// names are qualified, such as `org.example.AmplifierParam.gain`.
///
/// `get()` also accepts the short name `gain`, as long as no parameter has
/// exactly that name and only one qualified name ends in it. Everything else
/// works as on the map this wraps.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Parameters(BTreeMap<String, Value>);

impl Parameters {
    /// The name under which a parameter is held: `name` itself if a
    /// parameter has it, or else the one qualified name that ends in it.
    pub fn key(&self, name: &str) -> Option<&str> {
        if let Some((key, _)) = self.0.get_key_value(name) {
            return Some(key);
        }
        let mut matches = self.0.keys().filter(|key| {
            key.strip_suffix(name)
                .is_some_and(|qualifier| qualifier.ends_with('.'))
        });
        let found = matches.next()?;
        if matches.next().is_some() {
            log::warn!("more than one parameter is named {name}; use its qualified name");
            return None;
        }
        Some(found)
    }

    pub fn get(&self, name: &str) -> Option<&Value> {
        self.0.get(self.key(name)?)
    }

    /// A parameter as a Rust type, or `None` if it is absent or of another type.
    pub fn get_as<T: FromValue>(&self, name: &str) -> Option<T> {
        self.get(name).and_then(T::from_value)
    }

    pub fn contains_key(&self, name: &str) -> bool {
        self.key(name).is_some()
    }

    pub fn into_map(self) -> BTreeMap<String, Value> {
        self.0
    }
}

impl From<BTreeMap<String, Value>> for Parameters {
    fn from(values: BTreeMap<String, Value>) -> Parameters {
        Parameters(values)
    }
}

impl Deref for Parameters {
    type Target = BTreeMap<String, Value>;

    fn deref(&self) -> &BTreeMap<String, Value> {
        &self.0
    }
}

impl DerefMut for Parameters {
    fn deref_mut(&mut self) -> &mut BTreeMap<String, Value> {
        &mut self.0
    }
}

impl IntoIterator for Parameters {
    type Item = (String, Value);
    type IntoIter = std::collections::btree_map::IntoIter<String, Value>;

    fn into_iter(self) -> Self::IntoIter {
        self.0.into_iter()
    }
}

impl<'a> IntoIterator for &'a Parameters {
    type Item = (&'a String, &'a Value);
    type IntoIter = std::collections::btree_map::Iter<'a, String, Value>;

    fn into_iter(self) -> Self::IntoIter {
        self.0.iter()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn parameters(names: &[&str]) -> Parameters {
        names
            .iter()
            .enumerate()
            .map(|(i, name)| (name.to_string(), Value::Int(i as i64)))
            .collect::<BTreeMap<_, _>>()
            .into()
    }

    #[test]
    fn a_short_name_finds_the_one_qualified_name_that_ends_in_it() {
        let all = parameters(&["org.example.Amp.gain", "org.example.Amp.again"]);
        assert_eq!(all.get_as::<i32>("gain"), Some(0));
        assert_eq!(all.key("again"), Some("org.example.Amp.again"));
        assert_eq!(all.get_as::<i32>("org.example.Amp.gain"), Some(0));
        assert!(all.get("Amp.gain").is_some());
        assert!(all.get("ain").is_none());
        assert!(!all.contains_key("rate"));
    }

    #[test]
    fn an_exact_name_wins_over_a_qualified_one() {
        let all = parameters(&["gain", "org.example.Amp.gain"]);
        assert_eq!(all.get_as::<i32>("gain"), Some(0));
    }

    #[test]
    fn a_short_name_shared_by_two_parameters_finds_neither() {
        let all = parameters(&["org.example.Amp.gain", "org.example.Mixer.gain"]);
        assert!(all.get("gain").is_none());
        assert_eq!(all.get_as::<i32>("org.example.Mixer.gain"), Some(1));
    }
}
