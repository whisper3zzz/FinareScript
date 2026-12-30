#pragma once

#include "CoreMinimal.h"
#include "FinareNativeObjectRegistry.h"
#include "FinareNativeObjectValues.h"

#include <array>
#include <cstddef>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace UE::Finare::CppBinding
{
	inline constexpr uint64 FnvOffsetBasis = 14695981039346656037ull;
	inline constexpr uint64 FnvPrime = 1099511628211ull;

	constexpr uint64 HashBytes(const char* Data, size_t Length) noexcept
	{
		uint64 Hash = FnvOffsetBasis;
		for (size_t Index = 0; Index < Length; ++Index)
		{
			Hash ^= static_cast<uint8>(Data[Index]);
			Hash *= FnvPrime;
		}
		return Hash;
	}

	constexpr uint64 HashPath(const char* Path) noexcept
	{
		uint64 Hash = FnvOffsetBasis;
		for (size_t Index = 0; Path != nullptr && Path[Index] != '\0'; ++Index)
		{
			Hash ^= static_cast<uint8>(Path[Index]);
			Hash *= FnvPrime;
		}
		return Hash;
	}

	constexpr uint64 HashMemberPath(const char* TypePath, const char* MemberSuffix) noexcept
	{
		uint64 Hash = HashPath(TypePath);
		Hash ^= static_cast<uint8>(':');
		Hash *= FnvPrime;
		for (size_t Index = 0; MemberSuffix != nullptr && MemberSuffix[Index] != '\0'; ++Index)
		{
			Hash ^= static_cast<uint8>(MemberSuffix[Index]);
			Hash *= FnvPrime;
		}
		return Hash;
	}

	inline uint64 HashMemberPathRuntime(const char* TypePath, const char* MemberName, const char* Postfix = nullptr) noexcept
	{
		uint64 Hash = HashPath(TypePath);
		Hash ^= static_cast<uint8>(':');
		Hash *= FnvPrime;
		for (size_t Index = 0; MemberName != nullptr && MemberName[Index] != '\0'; ++Index)
		{
			Hash ^= static_cast<uint8>(MemberName[Index]);
			Hash *= FnvPrime;
		}
		if (Postfix != nullptr)
		{
			for (size_t Index = 0; Postfix[Index] != '\0'; ++Index)
			{
				Hash ^= static_cast<uint8>(Postfix[Index]);
				Hash *= FnvPrime;
			}
		}
		return Hash;
	}

	template <size_t N>
	struct TFixedPath
	{
		char Value[N]{};

		constexpr TFixedPath(const char (&Str)[N]) noexcept
		{
			for (size_t Index = 0; Index < N; ++Index)
			{
				Value[Index] = Str[Index];
			}
		}

		constexpr uint64 Hash() const noexcept
		{
			return HashBytes(Value, N > 0 ? N - 1 : 0);
		}

		constexpr const char* Data() const noexcept { return Value; }
	};

	template <typename T>
	struct TTypeInfo
	{
		static constexpr bool bRegistered = false;
		static constexpr uint64 TypeId = 0;
	};

	template <typename T>
	using TRawType = std::remove_cv_t<std::remove_reference_t<T>>;

	template <typename T>
	inline constexpr bool bIsTextType =
		std::is_same_v<TRawType<T>, FString> ||
		std::is_same_v<TRawType<T>, std::string>;

	template <typename T>
	inline constexpr bool bIsObjectPointer =
		std::is_pointer_v<TRawType<T>> &&
		TTypeInfo<std::remove_cv_t<std::remove_pointer_t<TRawType<T>>>>::bRegistered;

	template <typename T>
	inline constexpr bool bIsObjectReference =
		std::is_reference_v<T> &&
		!bIsTextType<T> &&
		TTypeInfo<TRawType<T>>::bRegistered;

	template <typename T>
	inline constexpr bool bRequiresTextChannel = bIsTextType<T>;

	template <typename T>
	struct TArgStorage
	{
		using Type = TRawType<T>;
	};

	template <typename T>
	requires bIsObjectPointer<T>
	struct TArgStorage<T>
	{
		using Type = std::remove_pointer_t<TRawType<T>>*;
	};

	template <typename T>
	requires bIsObjectReference<T>
	struct TArgStorage<T>
	{
		using Type = TRawType<T>*;
	};

	template <typename T>
	EFinareNativeObjectStatus DecodeArg(
		FFinareNativeObjectRegistry& Registry,
		uint64 Scope,
		const FFinareNativeValue& Cell,
		TConstArrayView<uint8> TextInput,
		typename TArgStorage<T>::Type& OutArg)
	{
		using Raw = TRawType<T>;
		if constexpr (bIsTextType<T>)
		{
			return UE::Finare::NativeObjectValues::ReadText(TextInput, Cell, OutArg);
		}
		else if constexpr (bIsObjectPointer<T>)
		{
			using Pointee = std::remove_cv_t<std::remove_pointer_t<Raw>>;
			void* Ptr = nullptr;
			const EFinareNativeObjectStatus Status =
				UE::Finare::NativeObjectValues::ReadObject(Registry, Scope, Cell, TTypeInfo<Pointee>::TypeId, true, Ptr);
			if (Status != EFinareNativeObjectStatus::Success)
			{
				return Status;
			}
			OutArg = static_cast<std::remove_pointer_t<Raw>*>(Ptr);
			return EFinareNativeObjectStatus::Success;
		}
		else if constexpr (bIsObjectReference<T>)
		{
			void* Ptr = nullptr;
			const EFinareNativeObjectStatus Status =
				UE::Finare::NativeObjectValues::ReadObject(Registry, Scope, Cell, TTypeInfo<Raw>::TypeId, false, Ptr);
			if (Status != EFinareNativeObjectStatus::Success || Ptr == nullptr)
			{
				return Status == EFinareNativeObjectStatus::Success ? EFinareNativeObjectStatus::InvalidArgument : Status;
			}
			OutArg = static_cast<Raw*>(Ptr);
			return EFinareNativeObjectStatus::Success;
		}
		else if constexpr (std::is_enum_v<Raw>)
		{
			const uint64 EnumTypeId = TTypeInfo<Raw>::bRegistered ? TTypeInfo<Raw>::TypeId : 0ull;
			return UE::Finare::NativeObjectValues::Read(Cell, OutArg, EnumTypeId)
				? EFinareNativeObjectStatus::Success
				: EFinareNativeObjectStatus::InvalidArgument;
		}
		else
		{
			return UE::Finare::NativeObjectValues::Read(Cell, OutArg)
				? EFinareNativeObjectStatus::Success
				: EFinareNativeObjectStatus::InvalidArgument;
		}
	}

	template <typename T>
	decltype(auto) ForwardArg(typename TArgStorage<T>::Type& Storage)
	{
		if constexpr (bIsObjectReference<T>)
		{
			return *Storage;
		}
		else
		{
			return Storage;
		}
	}

	template <typename T>
	EFinareNativeObjectStatus EncodeReturn(
		const T& Value,
		FFinareNativeValue& OutCell,
		TArray<uint8>& OutTextBytes,
		bool bUseTextChannel)
	{
		using Raw = TRawType<T>;
		if constexpr (bIsTextType<T>)
		{
			if (!bUseTextChannel)
			{
				return EFinareNativeObjectStatus::InvalidArgument;
			}
			return UE::Finare::NativeObjectValues::WriteText(Value, OutTextBytes, OutCell)
				? EFinareNativeObjectStatus::Success
				: EFinareNativeObjectStatus::InvalidArgument;
		}
		else if constexpr (std::is_enum_v<Raw>)
		{
			const uint64 EnumTypeId = TTypeInfo<Raw>::bRegistered ? TTypeInfo<Raw>::TypeId : 0ull;
			OutCell = UE::Finare::NativeObjectValues::Write(Value, EnumTypeId);
			return EFinareNativeObjectStatus::Success;
		}
		else
		{
			OutCell = UE::Finare::NativeObjectValues::Write(Value);
			return EFinareNativeObjectStatus::Success;
		}
	}

	template <typename T>
	EFinareNativeObjectStatus DecodeAllArgs(
		FFinareNativeObjectRegistry&,
		uint64,
		TConstArrayView<FFinareNativeValue>,
		TConstArrayView<uint8>,
		T*,
		std::index_sequence<>)
	{
		return EFinareNativeObjectStatus::Success;
	}

	template <typename Tuple, size_t... Indices>
	EFinareNativeObjectStatus DecodeTupleArgs(
		FFinareNativeObjectRegistry& Registry,
		uint64 Scope,
		TConstArrayView<FFinareNativeValue> Args,
		TConstArrayView<uint8> TextInput,
		Tuple& OutStorage,
		std::index_sequence<Indices...>)
	{
		if (Args.Num() != static_cast<int32>(sizeof...(Indices)))
		{
			return EFinareNativeObjectStatus::InvalidArgument;
		}
		EFinareNativeObjectStatus Status = EFinareNativeObjectStatus::Success;
		auto DecodeOne = [&](auto IdxConst)
		{
			if (Status != EFinareNativeObjectStatus::Success)
			{
				return;
			}
			constexpr size_t Idx = decltype(IdxConst)::value;
			using OrigArg = std::tuple_element_t<Idx, Tuple>;
			Status = DecodeArg<typename OrigArg::OrigType>(
				Registry, Scope, Args[static_cast<int32>(Idx)], TextInput, std::get<Idx>(OutStorage).Value);
		};
		(DecodeOne(std::integral_constant<size_t, Indices>{}), ...);
		return Status;
	}

	template <typename T>
	struct TWrappedArg
	{
		using OrigType = T;
		typename TArgStorage<T>::Type Value{};
	};

	inline constexpr uint8 MemoryKindUInt8 = 1;
	inline constexpr uint8 MemoryKindInt32 = 2;
	inline constexpr uint8 MemoryKindFloat32 = 3;
	inline constexpr uint8 MemoryKindFloat64 = 4;
	inline constexpr uint8 MemoryKindInt64 = 5;
	inline constexpr uint8 MemoryKindUInt32 = 6;

	template <typename TElement>
	constexpr uint8 GetMemoryElementKind() noexcept
	{
		if constexpr (std::is_same_v<TElement, uint8>) return MemoryKindUInt8;
		else if constexpr (std::is_same_v<TElement, int32>) return MemoryKindInt32;
		else if constexpr (std::is_same_v<TElement, float>) return MemoryKindFloat32;
		else if constexpr (std::is_same_v<TElement, double>) return MemoryKindFloat64;
		else if constexpr (std::is_same_v<TElement, int64>) return MemoryKindInt64;
		else if constexpr (std::is_same_v<TElement, uint32>) return MemoryKindUInt32;
		else static_assert(sizeof(TElement) == 0, "Unsupported memory buffer element type.");
	}

	template <typename TContainer>
	struct TContainerTraits
	{
		static constexpr bool bSupported = false;
	};

	template <typename TElement>
	struct TContainerTraits<TArray<TElement>>
	{
		static constexpr bool bSupported = true;
		static constexpr bool bIsStdVector = false;
		using ElementType = TElement;
	};

	template <typename TElement>
	struct TContainerTraits<std::vector<TElement>>
	{
		static constexpr bool bSupported = true;
		static constexpr bool bIsStdVector = true;
		using ElementType = TElement;
	};

	template <typename T>
	struct TMemberFnTraits;

	template <typename TClass, typename TRet, typename... TArgs>
	struct TMemberFnTraits<TRet (TClass::*)(TArgs...)>
	{
		using ClassType = TClass;
		using ReturnType = TRet;
		using ArgsTuple = std::tuple<TWrappedArg<TArgs>...>;
		static constexpr bool bConst = false;
		static constexpr bool bAnyText = (bRequiresTextChannel<TArgs> || ...) || bRequiresTextChannel<TRet>;
	};

	template <typename TClass, typename TRet, typename... TArgs>
	struct TMemberFnTraits<TRet (TClass::*)(TArgs...) const>
	{
		using ClassType = TClass;
		using ReturnType = TRet;
		using ArgsTuple = std::tuple<TWrappedArg<TArgs>...>;
		static constexpr bool bConst = true;
		static constexpr bool bAnyText = (bRequiresTextChannel<TArgs> || ...) || bRequiresTextChannel<TRet>;
	};

	template <typename T>
	struct TStaticFnTraits;

	template <typename TRet, typename... TArgs>
	struct TStaticFnTraits<TRet (*)(TArgs...)>
	{
		using ReturnType = TRet;
		using ArgsTuple = std::tuple<TWrappedArg<TArgs>...>;
		static constexpr bool bAnyText = (bRequiresTextChannel<TArgs> || ...) || bRequiresTextChannel<TRet>;
	};

	template <typename T>
	struct TMemberFieldTraits;

	template <typename TClass, typename TField>
	struct TMemberFieldTraits<TField TClass::*>
	{
		using ClassType = TClass;
		using FieldType = TField;
		static constexpr bool bIsText = bRequiresTextChannel<TField>;
	};

	template <typename T, typename TTuple, typename Fn, size_t... Indices>
	decltype(auto) ApplyWrappedArgs(Fn&& Callable, TTuple& Storage, std::index_sequence<Indices...>)
	{
		return Callable(ForwardArg<typename std::tuple_element_t<Indices, TTuple>::OrigType>(
			std::get<Indices>(Storage).Value)...);
	}

	template <typename T, TFixedPath TypePath>
	class TCppClassBuilder final
	{
		static_assert(!std::is_base_of_v<UObject, T>,
			"FINARE C++ bindings are for non-UObject native types only; UObject uses UHT reflection.");

	public:
		static constexpr uint64 TypeId = TypePath.Hash();

		template <typename... TArgs>
		TCppClassBuilder& Constructor(const char* MemberName = "#ctor")
		{
			constexpr bool bText = (bRequiresTextChannel<TArgs> || ...);
			const uint64 MemberId = HashMemberPathRuntime(TypePath.Data(), MemberName);
			if constexpr (bText)
			{
				FFinareNativeObjectMemberEntry Entry{};
				Entry.MemberId = MemberId;
				Entry.TextInvoke = &InvokeCtorImpl<true, TArgs...>;
				Members.Add(Entry);
			}
			else
			{
				FFinareNativeObjectMemberEntry Entry{};
				Entry.MemberId = MemberId;
				Entry.Invoke = &InvokeCtorFixedImpl<TArgs...>;
				Members.Add(Entry);
			}
			return *this;
		}

		template <typename TBase>
		TCppClassBuilder& BaseClass(uint64 BaseTypeId = TTypeInfo<TBase>::TypeId)
		{
			static_assert(std::is_base_of_v<TBase, T>, "TBase must be a base class of T.");
			checkf(BaseTypeId != 0, TEXT("BaseClass requires FINARE_DECLARE_CPP_TYPE or an explicit non-zero BaseTypeId."));
			FFinareNativeObjectCastEntry CastEntry{};
			CastEntry.DerivedType = TypeId;
			CastEntry.BaseType = BaseTypeId;
			CastEntry.Cast = [](void* Pointer) -> void*
			{
				return static_cast<TBase*>(static_cast<T*>(Pointer));
			};
			Casts.Add(CastEntry);
			return *this;
		}

		template <auto FieldPtr>
		TCppClassBuilder& ReadOnlyProperty(const char* Name)
		{
			using Traits = TMemberFieldTraits<decltype(FieldPtr)>;
			static_assert(std::is_same_v<typename Traits::ClassType, T> || std::is_base_of_v<typename Traits::ClassType, T>);
			FFinareNativeObjectMemberEntry GetEntry{};
			GetEntry.MemberId = HashMemberPathRuntime(TypePath.Data(), Name, "#get");
			if constexpr (Traits::bIsText)
			{
				GetEntry.TextInvoke = &GetTextFieldImpl<FieldPtr>;
			}
			else
			{
				GetEntry.Invoke = &GetFixedFieldImpl<FieldPtr>;
			}
			Members.Add(GetEntry);
			return *this;
		}

		template <auto FieldPtr>
		TCppClassBuilder& Property(const char* Name)
		{
			ReadOnlyProperty<FieldPtr>(Name);
			using Traits = TMemberFieldTraits<decltype(FieldPtr)>;
			FFinareNativeObjectMemberEntry SetEntry{};
			SetEntry.MemberId = HashMemberPathRuntime(TypePath.Data(), Name, "#set");
			if constexpr (Traits::bIsText)
			{
				SetEntry.TextInvoke = &SetTextFieldImpl<FieldPtr>;
			}
			else
			{
				SetEntry.Invoke = &SetFixedFieldImpl<FieldPtr>;
			}
			Members.Add(SetEntry);
			return *this;
		}

		template <auto FieldPtr>
		TCppClassBuilder& MemoryProperty(const char* Name, bool bWritable = true)
		{
			using Traits = TMemberFieldTraits<decltype(FieldPtr)>;
			using Container = TRawType<typename Traits::FieldType>;
			static_assert(TContainerTraits<Container>::bSupported,
				"MemoryProperty supports TArray<T> and std::vector<T>.");
			FFinareNativeObjectMemberEntry Entry{};
			Entry.MemberId = HashMemberPathRuntime(TypePath.Data(), Name, "#memory");
			if (bWritable)
			{
				Entry.Memory = &BorrowMemoryImpl<FieldPtr, true>;
			}
			else
			{
				Entry.Memory = &BorrowMemoryImpl<FieldPtr, false>;
			}
			Members.Add(Entry);
			return *this;
		}

		template <auto FnPtr>
		TCppClassBuilder& Method(const char* Name)
		{
			using Traits = TMemberFnTraits<decltype(FnPtr)>;
			static_assert(std::is_same_v<typename Traits::ClassType, T> || std::is_base_of_v<typename Traits::ClassType, T>);
			FFinareNativeObjectMemberEntry Entry{};
			Entry.MemberId = HashMemberPathRuntime(TypePath.Data(), Name);
			if constexpr (Traits::bAnyText)
			{
				Entry.TextInvoke = &InvokeMethodTextImpl<FnPtr>;
			}
			else
			{
				Entry.Invoke = &InvokeMethodFixedImpl<FnPtr>;
			}
			Members.Add(Entry);
			return *this;
		}

		template <auto FnPtr>
		TCppClassBuilder& OwnedMethod(const char* Name, uint64 ReturnTypeId = 0)
		{
			using Traits = TMemberFnTraits<decltype(FnPtr)>;
			using ReturnRaw = TRawType<typename Traits::ReturnType>;
			static_assert(std::is_pointer_v<ReturnRaw>, "OwnedMethod must return a raw pointer.");
			using Pointee = std::remove_cv_t<std::remove_pointer_t<ReturnRaw>>;
			const uint64 EffectiveTypeId = ReturnTypeId != 0 ? ReturnTypeId : TTypeInfo<Pointee>::TypeId;
			checkf(EffectiveTypeId != 0, TEXT("OwnedMethod requires a registered return type or explicit ReturnTypeId."));
			FFinareNativeObjectMemberEntry Entry{};
			Entry.MemberId = HashMemberPathRuntime(TypePath.Data(), Name);
			if (ReturnTypeId != 0)
			{
				// Explicit override only supported when matching registered type trait.
				checkf(ReturnTypeId == TTypeInfo<Pointee>::TypeId,
					TEXT("OwnedMethod explicit ReturnTypeId must match FINARE_DECLARE_CPP_TYPE."));
			}
			if constexpr (Traits::bAnyText)
			{
				Entry.TextInvoke = &InvokeObjectMethodTextImpl<FnPtr, true>;
			}
			else
			{
				Entry.Invoke = &InvokeObjectMethodFixedImpl<FnPtr, true>;
			}
			Members.Add(Entry);
			return *this;
		}

		template <auto FnPtr>
		TCppClassBuilder& BorrowedMethod(const char* Name, uint64 ReturnTypeId = 0)
		{
			using Traits = TMemberFnTraits<decltype(FnPtr)>;
			using ReturnRaw = TRawType<typename Traits::ReturnType>;
			static_assert(std::is_pointer_v<ReturnRaw>, "BorrowedMethod must return a raw pointer.");
			using Pointee = std::remove_cv_t<std::remove_pointer_t<ReturnRaw>>;
			const uint64 EffectiveTypeId = ReturnTypeId != 0 ? ReturnTypeId : TTypeInfo<Pointee>::TypeId;
			checkf(EffectiveTypeId != 0, TEXT("BorrowedMethod requires a registered return type or explicit ReturnTypeId."));
			if (ReturnTypeId != 0)
			{
				checkf(ReturnTypeId == TTypeInfo<Pointee>::TypeId,
					TEXT("BorrowedMethod explicit ReturnTypeId must match FINARE_DECLARE_CPP_TYPE."));
			}
			FFinareNativeObjectMemberEntry Entry{};
			Entry.MemberId = HashMemberPathRuntime(TypePath.Data(), Name);
			if constexpr (Traits::bAnyText)
			{
				Entry.TextInvoke = &InvokeObjectMethodTextImpl<FnPtr, false>;
			}
			else
			{
				Entry.Invoke = &InvokeObjectMethodFixedImpl<FnPtr, false>;
			}
			Members.Add(Entry);
			return *this;
		}

		template <auto FnPtr>
		TCppClassBuilder& StaticMethod(const char* Name)
		{
			using Traits = TStaticFnTraits<decltype(FnPtr)>;
			FFinareNativeObjectMemberEntry Entry{};
			Entry.MemberId = HashMemberPathRuntime(TypePath.Data(), Name);
			if constexpr (Traits::bAnyText)
			{
				Entry.TextInvoke = &InvokeStaticTextImpl<FnPtr>;
			}
			else
			{
				Entry.Invoke = &InvokeStaticFixedImpl<FnPtr>;
			}
			Members.Add(Entry);
			return *this;
		}

		template <auto FnPtr>
		TCppClassBuilder& OwnedStaticMethod(const char* Name)
		{
			using Traits = TStaticFnTraits<decltype(FnPtr)>;
			using ReturnRaw = TRawType<typename Traits::ReturnType>;
			static_assert(std::is_pointer_v<ReturnRaw>, "OwnedStaticMethod must return a raw pointer.");
			using Pointee = std::remove_cv_t<std::remove_pointer_t<ReturnRaw>>;
			static_assert(TTypeInfo<Pointee>::bRegistered, "OwnedStaticMethod return type must use FINARE_DECLARE_CPP_TYPE.");
			FFinareNativeObjectMemberEntry Entry{};
			Entry.MemberId = HashMemberPathRuntime(TypePath.Data(), Name);
			if constexpr (Traits::bAnyText)
			{
				Entry.TextInvoke = &InvokeOwnedStaticTextImpl<FnPtr>;
			}
			else
			{
				Entry.Invoke = &InvokeOwnedStaticFixedImpl<FnPtr>;
			}
			Members.Add(Entry);
			return *this;
		}

		FFinareNativeObjectLibrary Build() const
		{
			return FFinareNativeObjectLibrary(Members, Casts);
		}

	private:
		TArray<FFinareNativeObjectMemberEntry> Members;
		TArray<FFinareNativeObjectCastEntry> Casts;

		static EFinareNativeObjectStatus ResolveSelf(
			FFinareNativeObjectRegistry& Registry,
			uint64 Scope,
			FFinareNativeObjectHandle Target,
			T*& OutTyped)
		{
			void* RawPtr = nullptr;
			const EFinareNativeObjectStatus Status = Registry.Resolve(Scope, Target, TypeId, RawPtr);
			if (Status != EFinareNativeObjectStatus::Success)
			{
				return Status;
			}
			OutTyped = static_cast<T*>(RawPtr);
			return EFinareNativeObjectStatus::Success;
		}

		template <typename... TArgs>
		static EFinareNativeObjectStatus InvokeCtorFixedImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, FFinareNativeValue& OutValue, FFinareNativeObjectHandle& OutHandle)
		{
			TArray<uint8> UnusedText;
			return InvokeCtorImpl<false, TArgs...>(Registry, Scope, Target, Args, {}, OutValue, OutHandle, UnusedText);
		}

		template <bool bText, typename... TArgs>
		static EFinareNativeObjectStatus InvokeCtorImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, TConstArrayView<uint8> TextInput,
			FFinareNativeValue& OutValue, FFinareNativeObjectHandle& OutHandle, TArray<uint8>&)
		{
			if (Target.Value != 0)
			{
				return EFinareNativeObjectStatus::InvalidArgument;
			}
			OutValue = {};
			OutHandle = {};
			std::tuple<TWrappedArg<TArgs>...> Storage{};
			const EFinareNativeObjectStatus DecodeStatus = DecodeTupleArgs(
				Registry, Scope, Args, TextInput, Storage, std::index_sequence_for<TArgs...>{});
			if (DecodeStatus != EFinareNativeObjectStatus::Success)
			{
				return DecodeStatus;
			}
			TUniquePtr<T> Instance(ApplyWrappedArgs<T>(
				[](auto&&... Forwarded) -> T* { return new T(std::forward<decltype(Forwarded)>(Forwarded)...); },
				Storage, std::index_sequence_for<TArgs...>{}));
			const EFinareNativeObjectStatus RegStatus = Registry.RegisterOwned(
				Scope, TypeId, Instance.Get(),
				[](void* Pointer) { delete static_cast<T*>(Pointer); }, OutHandle);
			if (RegStatus == EFinareNativeObjectStatus::Success || RegStatus == EFinareNativeObjectStatus::WrongOwner)
			{
				static_cast<void>(Instance.Release());
			}
			return RegStatus;
		}

		template <auto FieldPtr>
		static EFinareNativeObjectStatus GetFixedFieldImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, FFinareNativeValue& OutValue, FFinareNativeObjectHandle&)
		{
			if (Args.Num() != 0) return EFinareNativeObjectStatus::InvalidArgument;
			T* Self = nullptr;
			const EFinareNativeObjectStatus Status = ResolveSelf(Registry, Scope, Target, Self);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			TArray<uint8> UnusedText;
			return EncodeReturn(Self->*FieldPtr, OutValue, UnusedText, false);
		}

		template <auto FieldPtr>
		static EFinareNativeObjectStatus GetTextFieldImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, TConstArrayView<uint8>,
			FFinareNativeValue& OutValue, FFinareNativeObjectHandle&, TArray<uint8>& OutBytes)
		{
			if (Args.Num() != 0) return EFinareNativeObjectStatus::InvalidArgument;
			T* Self = nullptr;
			const EFinareNativeObjectStatus Status = ResolveSelf(Registry, Scope, Target, Self);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			return EncodeReturn(Self->*FieldPtr, OutValue, OutBytes, true);
		}

		template <auto FieldPtr>
		static EFinareNativeObjectStatus SetFixedFieldImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, FFinareNativeValue&, FFinareNativeObjectHandle&)
		{
			if (Args.Num() != 1) return EFinareNativeObjectStatus::InvalidArgument;
			T* Self = nullptr;
			EFinareNativeObjectStatus Status = ResolveSelf(Registry, Scope, Target, Self);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			using FieldType = typename TMemberFieldTraits<decltype(FieldPtr)>::FieldType;
			typename TArgStorage<FieldType>::Type Decoded{};
			Status = DecodeArg<FieldType>(Registry, Scope, Args[0], {}, Decoded);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			Self->*FieldPtr = Decoded;
			return EFinareNativeObjectStatus::Success;
		}

		template <auto FieldPtr>
		static EFinareNativeObjectStatus SetTextFieldImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, TConstArrayView<uint8> TextInput,
			FFinareNativeValue&, FFinareNativeObjectHandle&, TArray<uint8>&)
		{
			if (Args.Num() != 1) return EFinareNativeObjectStatus::InvalidArgument;
			T* Self = nullptr;
			EFinareNativeObjectStatus Status = ResolveSelf(Registry, Scope, Target, Self);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			using FieldType = typename TMemberFieldTraits<decltype(FieldPtr)>::FieldType;
			typename TArgStorage<FieldType>::Type Decoded{};
			Status = DecodeArg<FieldType>(Registry, Scope, Args[0], TextInput, Decoded);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			Self->*FieldPtr = Decoded;
			return EFinareNativeObjectStatus::Success;
		}

		template <auto FieldPtr, bool bWritable>
		static EFinareNativeObjectStatus BorrowMemoryImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			uint8 Kind, uint32 ElementSize, bool bWrite, void*& OutData, int32& OutCount)
		{
			T* Self = nullptr;
			const EFinareNativeObjectStatus Status = ResolveSelf(Registry, Scope, Target, Self);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			using Container = TRawType<typename TMemberFieldTraits<decltype(FieldPtr)>::FieldType>;
			using Element = typename TContainerTraits<Container>::ElementType;
			if (Kind != GetMemoryElementKind<Element>() || ElementSize != sizeof(Element) || (!bWritable && bWrite))
			{
				return EFinareNativeObjectStatus::InvalidArgument;
			}
			auto& Buffer = Self->*FieldPtr;
			if constexpr (TContainerTraits<Container>::bIsStdVector)
			{
				if (Buffer.size() > (64u * 1024u * 1024u) / sizeof(Element)) return EFinareNativeObjectStatus::InvalidArgument;
				OutCount = static_cast<int32>(Buffer.size());
				OutData = const_cast<Element*>(Buffer.data());
			}
			else
			{
				if (static_cast<uint64>(Buffer.Num()) > (64u * 1024u * 1024u) / sizeof(Element)) return EFinareNativeObjectStatus::InvalidArgument;
				OutCount = Buffer.Num();
				OutData = const_cast<Element*>(Buffer.GetData());
			}
			return EFinareNativeObjectStatus::Success;
		}

		template <auto FnPtr>
		static EFinareNativeObjectStatus InvokeMethodFixedImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, FFinareNativeValue& OutValue, FFinareNativeObjectHandle& OutHandle)
		{
			TArray<uint8> UnusedText;
			return InvokeMethodTextImpl<FnPtr>(Registry, Scope, Target, Args, {}, OutValue, OutHandle, UnusedText);
		}

		template <auto FnPtr>
		static EFinareNativeObjectStatus InvokeMethodTextImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, TConstArrayView<uint8> TextInput,
			FFinareNativeValue& OutValue, FFinareNativeObjectHandle&, TArray<uint8>& OutBytes)
		{
			using Traits = TMemberFnTraits<decltype(FnPtr)>;
			using ReturnType = typename Traits::ReturnType;
			using Tuple = typename Traits::ArgsTuple;
			T* Self = nullptr;
			EFinareNativeObjectStatus Status = ResolveSelf(Registry, Scope, Target, Self);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			Tuple Storage{};
			Status = DecodeTupleArgs(
				Registry, Scope, Args, TextInput, Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			OutValue = {};
			if constexpr (std::is_void_v<ReturnType>)
			{
				ApplyWrappedArgs<T>(
					[Self](auto&&... Forwarded) { (Self->*FnPtr)(std::forward<decltype(Forwarded)>(Forwarded)...); },
					Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
				return EFinareNativeObjectStatus::Success;
			}
			else
			{
				decltype(auto) Result = ApplyWrappedArgs<T>(
					[Self](auto&&... Forwarded) -> ReturnType { return (Self->*FnPtr)(std::forward<decltype(Forwarded)>(Forwarded)...); },
					Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
				return EncodeReturn(Result, OutValue, OutBytes, Traits::bAnyText);
			}
		}

		template <auto FnPtr, bool bOwned>
		static EFinareNativeObjectStatus InvokeObjectMethodFixedImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, FFinareNativeValue& OutValue, FFinareNativeObjectHandle& OutHandle)
		{
			TArray<uint8> UnusedText;
			return InvokeObjectMethodTextImpl<FnPtr, bOwned>(Registry, Scope, Target, Args, {}, OutValue, OutHandle, UnusedText);
		}

		template <auto FnPtr, bool bOwned>
		static EFinareNativeObjectStatus InvokeObjectMethodTextImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, TConstArrayView<uint8> TextInput,
			FFinareNativeValue& OutValue, FFinareNativeObjectHandle& OutHandle, TArray<uint8>&)
		{
			using Traits = TMemberFnTraits<decltype(FnPtr)>;
			using ReturnPtr = TRawType<typename Traits::ReturnType>;
			using Pointee = std::remove_cv_t<std::remove_pointer_t<ReturnPtr>>;
			T* Self = nullptr;
			EFinareNativeObjectStatus Status = ResolveSelf(Registry, Scope, Target, Self);
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			using Tuple = typename Traits::ArgsTuple;
			Tuple Storage{};
			Status = DecodeTupleArgs(
				Registry, Scope, Args, TextInput, Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			OutValue = {};
			OutHandle = {};
			auto* RawResult = ApplyWrappedArgs<T>(
				[Self](auto&&... Forwarded) -> ReturnPtr { return (Self->*FnPtr)(std::forward<decltype(Forwarded)>(Forwarded)...); },
				Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
			if constexpr (bOwned)
			{
				TUniquePtr<Pointee> Guard(const_cast<Pointee*>(RawResult));
				const EFinareNativeObjectStatus RegStatus = Registry.RegisterOwned(
					Scope, TTypeInfo<Pointee>::TypeId, Guard.Get(),
					[](void* Pointer) { delete static_cast<Pointee*>(Pointer); }, OutHandle);
				if (RegStatus == EFinareNativeObjectStatus::Success || RegStatus == EFinareNativeObjectStatus::WrongOwner)
				{
					static_cast<void>(Guard.Release());
				}
				return RegStatus;
			}
			else
			{
				return Registry.RegisterBorrowed(
					Scope, TTypeInfo<Pointee>::TypeId, const_cast<Pointee*>(RawResult), Target, OutHandle);
			}
		}

		template <auto FnPtr>
		static EFinareNativeObjectStatus InvokeStaticFixedImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, FFinareNativeValue& OutValue, FFinareNativeObjectHandle& OutHandle)
		{
			TArray<uint8> UnusedText;
			return InvokeStaticTextImpl<FnPtr>(Registry, Scope, Target, Args, {}, OutValue, OutHandle, UnusedText);
		}

		template <auto FnPtr>
		static EFinareNativeObjectStatus InvokeStaticTextImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, TConstArrayView<uint8> TextInput,
			FFinareNativeValue& OutValue, FFinareNativeObjectHandle&, TArray<uint8>& OutBytes)
		{
			if (Target.Value != 0) return EFinareNativeObjectStatus::InvalidArgument;
			using Traits = TStaticFnTraits<decltype(FnPtr)>;
			using ReturnType = typename Traits::ReturnType;
			using Tuple = typename Traits::ArgsTuple;
			Tuple Storage{};
			const EFinareNativeObjectStatus Status = DecodeTupleArgs(
				Registry, Scope, Args, TextInput, Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			OutValue = {};
			if constexpr (std::is_void_v<ReturnType>)
			{
				ApplyWrappedArgs<T>(
					[](auto&&... Forwarded) { (*FnPtr)(std::forward<decltype(Forwarded)>(Forwarded)...); },
					Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
				return EFinareNativeObjectStatus::Success;
			}
			else
			{
				decltype(auto) Result = ApplyWrappedArgs<T>(
					[](auto&&... Forwarded) -> ReturnType { return (*FnPtr)(std::forward<decltype(Forwarded)>(Forwarded)...); },
					Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
				return EncodeReturn(Result, OutValue, OutBytes, Traits::bAnyText);
			}
		}

		template <auto FnPtr>
		static EFinareNativeObjectStatus InvokeOwnedStaticFixedImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, FFinareNativeValue& OutValue, FFinareNativeObjectHandle& OutHandle)
		{
			TArray<uint8> UnusedText;
			return InvokeOwnedStaticTextImpl<FnPtr>(Registry, Scope, Target, Args, {}, OutValue, OutHandle, UnusedText);
		}

		template <auto FnPtr>
		static EFinareNativeObjectStatus InvokeOwnedStaticTextImpl(
			FFinareNativeObjectRegistry& Registry, uint64 Scope, FFinareNativeObjectHandle Target,
			TConstArrayView<FFinareNativeValue> Args, TConstArrayView<uint8> TextInput,
			FFinareNativeValue& OutValue, FFinareNativeObjectHandle& OutHandle, TArray<uint8>&)
		{
			if (Target.Value != 0) return EFinareNativeObjectStatus::InvalidArgument;
			using Traits = TStaticFnTraits<decltype(FnPtr)>;
			using ReturnPtr = TRawType<typename Traits::ReturnType>;
			using Pointee = std::remove_cv_t<std::remove_pointer_t<ReturnPtr>>;
			using Tuple = typename Traits::ArgsTuple;
			Tuple Storage{};
			const EFinareNativeObjectStatus Status = DecodeTupleArgs(
				Registry, Scope, Args, TextInput, Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
			if (Status != EFinareNativeObjectStatus::Success) return Status;
			OutValue = {};
			OutHandle = {};
			auto* RawResult = ApplyWrappedArgs<T>(
				[](auto&&... Forwarded) -> ReturnPtr { return (*FnPtr)(std::forward<decltype(Forwarded)>(Forwarded)...); },
				Storage, std::make_index_sequence<std::tuple_size_v<Tuple>>{});
			TUniquePtr<Pointee> Guard(const_cast<Pointee*>(RawResult));
			const EFinareNativeObjectStatus RegStatus = Registry.RegisterOwned(
				Scope, TTypeInfo<Pointee>::TypeId, Guard.Get(),
				[](void* Pointer) { delete static_cast<Pointee*>(Pointer); }, OutHandle);
			if (RegStatus == EFinareNativeObjectStatus::Success || RegStatus == EFinareNativeObjectStatus::WrongOwner)
			{
				static_cast<void>(Guard.Release());
			}
			return RegStatus;
		}
	};
}

namespace UE::Finare
{
	template <typename T, CppBinding::TFixedPath TypePath>
	CppBinding::TCppClassBuilder<T, TypePath> DefineCppClass()
	{
		return CppBinding::TCppClassBuilder<T, TypePath>{};
	}
}

#define FINARE_DECLARE_CPP_TYPE(CppType, TypePathLiteral) \
	template <> \
	struct UE::Finare::CppBinding::TTypeInfo<CppType> \
	{ \
		static constexpr bool bRegistered = true; \
		static constexpr uint64 TypeId = UE::Finare::CppBinding::HashPath(TypePathLiteral); \
	}
