//! The `#[fjage::message]` and `#[fjage::enumeration]` attributes. Use them through the `fjage` crate.

use proc_macro::TokenStream;
use quote::{format_ident, quote, quote_spanned};
use syn::parse::{Parse, ParseStream};
use syn::spanned::Spanned;
use syn::{Data, DeriveInput, Expr, Fields, Ident, LitStr, Path, Token, parse_macro_input};

struct Args {
    class_name: LitStr,
    perf: Ident,
    parent: Option<Path>,
}

impl Parse for Args {
    fn parse(input: ParseStream) -> syn::Result<Self> {
        let class_name: LitStr = input.parse()?;
        let mut perf = None;
        let mut parent = None;
        while !input.is_empty() {
            input.parse::<Token![,]>()?;
            if input.is_empty() {
                break;
            }
            let key: Ident = input.parse()?;
            input.parse::<Token![=]>()?;
            match key.to_string().as_str() {
                "perf" => perf = Some(input.parse()?),
                "parent" => parent = Some(input.parse()?),
                _ => return Err(syn::Error::new(key.span(), "expected `perf` or `parent`")),
            }
        }
        let perf = perf.ok_or_else(|| {
            syn::Error::new(
                class_name.span(),
                "missing `perf = ...`, for example `perf = Request`",
            )
        })?;
        Ok(Args {
            class_name,
            perf,
            parent,
        })
    }
}

fn camel_case(name: &str) -> String {
    let mut out = String::new();
    let mut upper = false;
    for c in name.chars() {
        if c == '_' {
            upper = !out.is_empty();
        } else if upper {
            out.extend(c.to_uppercase());
            upper = false;
        } else {
            out.push(c);
        }
    }
    out
}

const COMMON: [&str; 6] = [
    "message_id",
    "perf",
    "recipient",
    "sender",
    "in_reply_to",
    "sent_at",
];

/// Turns a struct into a fjåge message.
///
/// ```ignore
/// #[fjage::message("com.example.WeatherForecastReq", perf = Request)]
/// pub struct WeatherForecastReq {
///     pub city: Option<String>,
///     #[default(1)]
///     pub days: i32,
/// }
/// ```
///
/// The attribute takes the fully qualified class name, the default
/// performative, and optionally `parent = ParentMessage` for a child class.
///
/// It adds the fields every message has (`message_id`, `perf`, `recipient`,
/// `sender`, `in_reply_to` and `sent_at`), and implements `Message`, `Default`,
/// `Clone` and `Debug`.
///
/// A field `script_args` is sent as `scriptArgs`. A field can give another
/// JSON name with `#[name("...")]`, and a starting value with `#[default(...)]`.
///
/// An array of numbers is sent in a packed form that Java reads only into a
/// primitive array, such as `int[]`. A field that is a `List<Integer>` or a
/// `Double[]` in Java must be tagged `#[list]`, which sends it as a plain
/// JSON array. The tag is for `Vec<i32>`, `Vec<i64>`, `Vec<f32>` and `Vec<f64>`.
#[proc_macro_attribute]
pub fn message(args: TokenStream, input: TokenStream) -> TokenStream {
    let args = parse_macro_input!(args as Args);
    let input = parse_macro_input!(input as DeriveInput);
    expand(args, input)
        .unwrap_or_else(|e| e.to_compile_error())
        .into()
}

fn expand(args: Args, input: DeriveInput) -> syn::Result<proc_macro2::TokenStream> {
    let Data::Struct(data) = &input.data else {
        return Err(syn::Error::new(input.span(), "a message must be a struct"));
    };
    let Fields::Named(named) = &data.fields else {
        return Err(syn::Error::new(
            input.span(),
            "a message must have named fields",
        ));
    };
    if !input.generics.params.is_empty() {
        return Err(syn::Error::new(
            input.generics.span(),
            "a message cannot have type parameters",
        ));
    }

    let mut declarations = Vec::new();
    let mut defaults = Vec::new();
    let mut encoders = Vec::new();
    let mut decoders = Vec::new();
    let mut json_names = Vec::new();
    for field in &named.named {
        let ident = field.ident.as_ref().unwrap();
        let rust_name = ident.to_string();
        let rust_name = rust_name.trim_start_matches("r#");
        if COMMON.contains(&rust_name) || rust_name == "received_as" {
            return Err(syn::Error::new(
                ident.span(),
                "every message already has this field",
            ));
        }
        let mut json_name = camel_case(rust_name);
        let mut default: Option<Expr> = None;
        let mut list = false;
        let mut kept = Vec::new();
        for attr in &field.attrs {
            if attr.path().is_ident("name") {
                json_name = attr.parse_args::<LitStr>()?.value();
            } else if attr.path().is_ident("list") {
                attr.meta.require_path_only()?;
                list = true;
            } else if attr.path().is_ident("default") {
                default = Some(attr.parse_args()?);
            } else {
                kept.push(attr);
            }
        }
        let (vis, ty) = (&field.vis, &field.ty);
        declarations.push(quote! { #(#kept)* #vis #ident: #ty });
        defaults.push(match default {
            Some(expr) => quote! { #ident: ::core::convert::Into::into(#expr) },
            None => quote! { #ident: ::core::default::Default::default() },
        });
        json_names.push(json_name.clone());
        encoders.push(if list {
            quote_spanned! { ty.span() =>
                msg.set(#json_name, <#ty as ::fjage::__private::ListField>::to_list(&self.#ident));
            }
        } else {
            quote! { msg.set(#json_name, ::core::clone::Clone::clone(&self.#ident)); }
        });
        decoders.push(quote! {
            let found = match msg.get(#json_name) {
                ::core::option::Option::Some(value) => {
                    let found = ::fjage::FromValue::from_field(value, msg);
                    if found.is_none() {
                        ::fjage::__private::field_mismatch(Self::CLASS, #json_name);
                    }
                    found
                }
                ::core::option::Option::None => ::core::option::Option::None,
            };
            if let ::core::option::Option::Some(v) = found.or_else(::fjage::FromValue::unset) {
                out.#ident = v;
            }
        });
    }

    let (attrs, vis, name) = (&input.attrs, &input.vis, &input.ident);
    let (class_name, perf) = (&args.class_name, &args.perf);
    let parent = match &args.parent {
        Some(path) => quote! { ::core::option::Option::Some(<#path>::CLASS) },
        None => quote! { ::core::option::Option::None },
    };
    let common = COMMON.map(|f| format_ident!("{f}"));

    Ok(quote! {
        #(#attrs)*
        #[derive(::core::clone::Clone, ::core::fmt::Debug)]
        #vis struct #name {
            pub message_id: ::std::string::String,
            pub perf: ::core::option::Option<::fjage::Performative>,
            pub recipient: ::core::option::Option<::fjage::AgentID>,
            pub sender: ::core::option::Option<::fjage::AgentID>,
            pub in_reply_to: ::core::option::Option<::std::string::String>,
            pub sent_at: ::core::option::Option<i64>,
            #[doc(hidden)]
            pub received_as: ::fjage::__private::Origin,
            #(#declarations,)*
        }

        impl #name {
            /// The fully qualified class name of this message.
            pub const CLASS: &'static str = #class_name;
        }

        impl ::core::default::Default for #name {
            fn default() -> Self {
                Self {
                    message_id: ::fjage::new_message_id(),
                    perf: ::core::option::Option::Some(::fjage::Performative::#perf),
                    recipient: ::core::option::Option::None,
                    sender: ::core::option::Option::None,
                    in_reply_to: ::core::option::Option::None,
                    sent_at: ::core::option::Option::None,
                    received_as: ::core::default::Default::default(),
                    #(#defaults,)*
                }
            }
        }

        impl ::fjage::Message for #name {
            fn class_name(&self) -> &str {
                self.received_as.class_name(Self::CLASS)
            }

            fn encode(&self) -> ::fjage::GenericMessage {
                let mut msg = self.received_as.message(Self::CLASS, ::fjage::Performative::#perf);
                #(msg.#common = ::core::clone::Clone::clone(&self.#common);)*
                #(#encoders)*
                msg
            }

            fn decode(msg: &::fjage::GenericMessage) -> ::core::option::Option<Self> {
                if !<Self as ::fjage::Message>::accepts(::fjage::Message::class_name(msg)) {
                    return ::core::option::Option::None;
                }
                let mut out = <Self as ::core::default::Default>::default();
                #(out.#common = ::core::clone::Clone::clone(&msg.#common);)*
                #(#decoders)*
                out.received_as = ::fjage::__private::Origin::of(msg, Self::CLASS, &[#(#json_names),*]);
                ::core::option::Option::Some(out)
            }

            fn accepts(class_name: &str) -> bool {
                ::fjage::__private::is_class_or_child(class_name, Self::CLASS)
            }

            fn register() {
                ::fjage::__private::register_class(Self::CLASS, #parent);
            }
        }
    })
}

fn java_constant(name: &str) -> String {
    let chars: Vec<char> = name.chars().collect();
    let mut out = String::new();
    for (i, &c) in chars.iter().enumerate() {
        let after_lower = i > 0 && (chars[i - 1].is_lowercase() || chars[i - 1].is_ascii_digit());
        let before_lower = i > 0 && chars.get(i + 1).is_some_and(|next| next.is_lowercase());
        if c.is_uppercase() && (after_lower || before_lower) {
            out.push('_');
        }
        out.extend(c.to_uppercase());
    }
    out
}

/// Turns an enum into a value that a message field or a parameter can hold.
///
/// ```ignore
/// #[fjage::enumeration]
/// pub enum Priority {
///     Normal,
///     VeryHigh,
/// }
///
/// #[fjage::enumeration("com.example.Mode")]
/// pub enum Mode {
///     Idle,
///     Active,
/// }
/// ```
///
/// fjåge sends an enum as the name of its value. `Priority::VeryHigh` is sent
/// as `VERY_HIGH`, which is how Java sends a plain enum. With a Java class
/// name, `Mode::Active` is sent as `com.example.Mode.ACTIVE`, which is how
/// Java sends an enum that implements `Parameter` or is registered with
/// `EnumTypeAdapter`.
///
/// A value can give another name with `#[name("...")]`.
///
/// The attribute implements `Clone`, `Copy`, `Debug`, `PartialEq` and `Eq`.
#[proc_macro_attribute]
pub fn enumeration(args: TokenStream, input: TokenStream) -> TokenStream {
    let class_name = parse_macro_input!(args as Option<LitStr>);
    let input = parse_macro_input!(input as DeriveInput);
    expand_enumeration(class_name, input)
        .unwrap_or_else(|e| e.to_compile_error())
        .into()
}

fn expand_enumeration(
    class_name: Option<LitStr>,
    input: DeriveInput,
) -> syn::Result<proc_macro2::TokenStream> {
    let Data::Enum(data) = &input.data else {
        return Err(syn::Error::new(
            input.span(),
            "an enumeration must be an enum",
        ));
    };
    let prefix = class_name.map_or(String::new(), |c| format!("{}.", c.value()));
    let mut declarations = Vec::new();
    let mut idents = Vec::new();
    let mut names = Vec::new();
    for variant in &data.variants {
        if !matches!(variant.fields, Fields::Unit) {
            return Err(syn::Error::new(
                variant.span(),
                "a value of an enumeration cannot hold data",
            ));
        }
        let ident = &variant.ident;
        let mut name = java_constant(&ident.to_string());
        let mut kept = Vec::new();
        for attr in &variant.attrs {
            if attr.path().is_ident("name") {
                name = attr.parse_args::<LitStr>()?.value();
            } else {
                kept.push(attr);
            }
        }
        let discriminant = variant
            .discriminant
            .as_ref()
            .map(|(eq, expr)| quote! { #eq #expr });
        declarations.push(quote! { #(#kept)* #ident #discriminant });
        idents.push(ident);
        names.push(format!("{prefix}{name}"));
    }
    let (attrs, vis, name) = (&input.attrs, &input.vis, &input.ident);
    Ok(quote! {
        #(#attrs)*
        #[derive(::core::clone::Clone, ::core::marker::Copy, ::core::fmt::Debug, ::core::cmp::PartialEq, ::core::cmp::Eq)]
        #vis enum #name {
            #(#declarations),*
        }

        impl ::core::convert::From<#name> for ::fjage::Value {
            fn from(value: #name) -> ::fjage::Value {
                ::fjage::Value::from(match value {
                    #(#name::#idents => #names),*
                })
            }
        }

        impl ::fjage::FromValue for #name {
            fn from_value(value: &::fjage::Value) -> ::core::option::Option<Self> {
                match <::std::string::String as ::fjage::FromValue>::from_value(value)?.as_str() {
                    #(#names => ::core::option::Option::Some(#name::#idents),)*
                    _ => ::core::option::Option::None,
                }
            }
        }
    })
}
